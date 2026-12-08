/****************************************************************
BeebEm - BBC Micro and Master 128 Emulator
Copyright (C) 2006  Jon Welch

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public
License along with this program; if not, write to the Free
Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
Boston, MA  02110-1301, USA.
****************************************************************/

// Created by Jon Welch on 27/08/2006.

#ifdef _WIN32
#include <windows.h>
#include "BeebWin.h"
#else
#include "Host.h"
#endif

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <vector>

#include "Csw.h"
#include "6502core.h"
#include "Debug.h"
#include "Log.h"
#include "Serial.h"
#include "Sound.h"
#include "Uef.h"
#include "UefState.h"

#include "zlib/zlib.h"

static std::vector<unsigned char> csw_buff;
struct CSWCheckpoint {
	int offset;
	uint64_t samples;
};
static std::vector<CSWCheckpoint> checkpoints;
static uint64_t totalSamples = 0;
static uint64_t playedSamples = 0;


static int csw_tonecount;

CSWState csw_state;

enum class CSWDataState {
	ReceivingData,
	StopBits,
	ToneOrStartBit
};

static CSWDataState csw_datastate;
int csw_bit;
int csw_pulselen;
int csw_ptr;
static unsigned sampleRate;
static bool finished;
static int csw_byte;
int csw_pulsecount;
static int bit_count;
int CSWPollCycles;

static uint32_t ReadCSW32(const unsigned char* bytes)
{
	return uint32_t(bytes[0]) | (uint32_t(bytes[1]) << 8) |
	       (uint32_t(bytes[2]) << 16) | (uint32_t(bytes[3]) << 24);
}

static uint32_t ReadPulse(const std::vector<unsigned char>& buffer, int& offset)
{
	const uint32_t pulse = buffer[offset++];
	if (pulse) return pulse;
	if (buffer.size() - offset < 4) return 0;
	const auto extended = ReadCSW32(buffer.data() + offset);
	offset += 4;
	return extended;
}

void CSWSeek(int offset)
{
	csw_state = CSWState::WaitingForTone;
	csw_datastate = CSWDataState::ReceivingData;
	csw_bit = 0;
	csw_pulselen = 0;
	const int requested = std::clamp(offset, 0, static_cast<int>(csw_buff.size()));
	csw_ptr = 0;
	playedSamples = 0;
	const auto checkpoint = std::upper_bound(checkpoints.begin(), checkpoints.end(), requested,
		[](int byte, const CSWCheckpoint& indexed) { return byte < indexed.offset; });
	if (checkpoint != checkpoints.begin())
	{
		const auto& start = *(checkpoint - 1);
		csw_ptr = start.offset;
		playedSamples = start.samples;
	}
	while (csw_ptr < requested)
	{
		int next = csw_ptr;
		const auto pulse = ReadPulse(csw_buff, next);
		if (next > requested) break;
		csw_ptr = next;
		playedSamples += pulse;
	}
	csw_pulsecount = -1;
	csw_tonecount = 0;
	csw_byte = 0;
	bit_count = -1;
	finished = false;
}

bool CSWAtEnd()
{
	return finished;
}

double CSWElapsedSeconds()
{
	return sampleRate ? static_cast<double>(playedSamples) / sampleRate : 0.0;
}

double CSWDurationSeconds()
{
	return sampleRate ? static_cast<double>(totalSamples) / sampleRate : 0.0;
}

CSWResult CSWOpen(const char *FileName)
{
	struct Close { void operator()(FILE* file) const { fclose(file); } };
	const std::unique_ptr<FILE, Close> file(fopen(FileName, "rb"));
	if (!file) return CSWResult::OpenFailed;

	constexpr int v1HeaderSize = 0x20;
	constexpr int v2HeaderSize = 0x34;
	unsigned char header[v2HeaderSize];
	if (fread(header, 1, v1HeaderSize, file.get()) != v1HeaderSize ||
	    memcmp(header, "Compressed Square Wave", 0x16) != 0 || header[0x16] != 0x1a)
		return CSWResult::InvalidCSWFile;

	uint32_t rate;
	int compression;
	long start;
	switch (header[0x17])
	{
	case 1:
		rate = uint32_t(header[0x19]) | (uint32_t(header[0x1a]) << 8);
		compression = header[0x1b];
		start = v1HeaderSize;
		if (compression != 1) return CSWResult::InvalidCSWFile;
		break;
	case 2:
		if (fread(header + v1HeaderSize, 1, v2HeaderSize - v1HeaderSize, file.get()) !=
		    v2HeaderSize - v1HeaderSize)
			return CSWResult::InvalidCSWFile;
		rate = ReadCSW32(header + 0x19);
		compression = header[0x21];
		start = v2HeaderSize + header[0x23];
		if (compression != 1 && compression != 2) return CSWResult::InvalidCSWFile;
		break;
	default:
		return CSWResult::InvalidCSWFile;
	}
	if (rate < 8000 || rate > 192000) return CSWResult::InvalidCSWFile;

	if (fseek(file.get(), 0, SEEK_END) != 0) return CSWResult::ReadFailed;
	const long end = ftell(file.get());
	constexpr long maxSize = 16 * 1024 * 1024;
	if (end <= start || end - start > maxSize || fseek(file.get(), start, SEEK_SET) != 0)
		return CSWResult::ReadFailed;

	try
	{
		std::vector<unsigned char> samples(end - start);
		if (fread(samples.data(), 1, samples.size(), file.get()) != samples.size())
			return CSWResult::ReadFailed;
		if (compression == 2)
		{
			std::vector<unsigned char> inflated(maxSize);
			unsigned long size = inflated.size();
			if (uncompress(inflated.data(), &size, samples.data(), samples.size()) != Z_OK)
				return CSWResult::ReadFailed;
			inflated.resize(size);
			samples.swap(inflated);
		}

		// Build a sparse index while validating pulses, so seeking does not rescan the tape.
		std::vector<CSWCheckpoint> index;
		uint64_t duration = 0;
		int nextCheckpoint = 0;
		for (int offset = 0; static_cast<std::size_t>(offset) < samples.size();)
		{
			if (offset >= nextCheckpoint)
			{
				index.push_back({offset, duration});
				nextCheckpoint = offset + 4096;
			}
			const auto pulse = ReadPulse(samples, offset);
			if (!pulse) return CSWResult::ReadFailed;
			duration += pulse;
			if (duration > uint64_t(rate) * 3600) return CSWResult::ReadFailed;
		}
		if (!duration) return CSWResult::ReadFailed;
		csw_buff.swap(samples);
		checkpoints.swap(index);
		totalSamples = duration;
	}
	catch (const std::bad_alloc&)
	{
		return CSWResult::ReadFailed;
	}

	sampleRate = rate;
	CSWPollCycles = CPU_CYCLES_PER_SECOND / rate - 1;
	CSWSeek(0);
	return CSWResult::Success;
}

void CSWClose()
{
	std::vector<unsigned char>().swap(csw_buff);
	checkpoints.clear();
	totalSamples = 0;
	CSWSeek(0);
}

/*
void HexDump(const char *buff, int count)
{
	char info[80];

	for (int a = 0; a < count; a += 16) {
		sprintf(info, "%04X  ", a);

		for (int b = 0; b < 16; ++b) {
			sprintf(info+strlen(info), "%02X ", buff[a+b]);
		}

		for (int b = 0; b < 16; ++b) {
			int v = buff[a+b];
			if (v < 32 || v > 127)
				v = '.';
			sprintf(info+strlen(info), "%c", v);
		}

		WriteLog("%s\n", info);
	}
}
*/

void CSWCreateTapeMap(std::vector<TapeMapEntry>& TapeMap)
{
	CSWState last_state = CSWState::Undefined;
	unsigned char block[65535];
	int block_ptr = -1;

	int n;
	char name[11];
	bool std_last_block = true;
	int last_tone = 0;
	int retriedTone = -1;
	const auto previousDivider = SerialACIA.ClkDivide;
	int pulseStart = csw_ptr;

	SerialACIA.ClkDivide = 16;

	TapeMap.clear();

	int start_time = 0;
	int blk_num = 0;

	char desc[100];

	while (!CSWAtEnd())
	{
		if (bit_count > 0) bit_count = 0;
		last_state = csw_state;
		int data = CSWPoll();
		if (csw_state == CSWState::WaitingForTone && csw_tonecount == 0)
			pulseStart = csw_ptr;

		if (last_state == CSWState::Tone && csw_state == CSWState::Data)
		{
			block_ptr = 0;
			memset(block, 0, 32);
			start_time = last_tone;
		}

		if (last_state != csw_state && csw_state == CSWState::Tone)
		{
			// Remember start position of last tone state
			last_tone = pulseStart;
		}

		if (last_state == CSWState::Data && csw_state == CSWState::WaitingForTone && block_ptr > 0)
		{
			// WriteLog("Decoded Block of length %d, starting at %d\n", block_ptr, start_time);
			// HexDump(block, block_ptr);

			if (block_ptr == 1 && block[0] == 0x80 && SerialACIA.ClkDivide != 64 &&
			    retriedTone != last_tone) // 300 baud block?
			{
				SerialACIA.ClkDivide = 64;
				retriedTone = last_tone;
				CSWSeek(last_tone);
				pulseStart = last_tone;
				block_ptr = -1;
				// WriteLog("Detected 300 baud block, resetting ptr to %d\n", csw_ptr);
				continue;
			}

			if (block_ptr == 3 && SerialACIA.ClkDivide != 16 && retriedTone != last_tone) // 1200 baud block ?
			{
				SerialACIA.ClkDivide = 16;
				retriedTone = last_tone;
				CSWSeek(last_tone);
				pulseStart = last_tone;
				block_ptr = -1;
				// WriteLog("Detected 1200 baud block, resetting ptr to %d\n", csw_ptr);
				continue;
			}

			// End of block, standard header?
			if (block_ptr > 20 && block[0] == 0x2A)
			{
				if (!std_last_block)
				{
					// Change of block type, must be first block
					blk_num = 0;

					if (!TapeMap.empty() && !TapeMap.back().desc.empty())
					{
						TapeMap.emplace_back("", start_time);
					}
				}

				// Pull file name from block
				n = 1;
				while (block[n] != 0 && block[n] >= 32 && n <= 10)
				{
					name[n - 1] = block[n];
					n++;
				}
				name[n - 1] = 0;

				if (name[0] != 0)
				{
					sprintf(desc, "%-12s %02X  Length %04X", name, blk_num, block_ptr);
				}
				else
				{
					sprintf(desc, "<No name>    %02X  Length %04X", blk_num, block_ptr);
				}

				TapeMap.emplace_back(desc, start_time);

				// Is this the last block for this file?
				const auto flagsIndex = strlen(name) + 14;
				if (flagsIndex < static_cast<std::size_t>(block_ptr) && (block[flagsIndex] & 0x80))
				{
					blk_num = -1;
					TapeMap.emplace_back("", csw_ptr);
				}

				std_last_block = true;
			}
			else
			{
				if (std_last_block)
				{
					// Change of block type, must be first block
					blk_num = 0;

					if (!TapeMap.empty() && !TapeMap.back().desc.empty())
					{
						TapeMap.emplace_back("", csw_ptr);
					}
				}

				sprintf(desc, "Non-standard %02X  Length %04X", blk_num, block_ptr);

				TapeMap.emplace_back(desc, start_time);
				std_last_block = false;
			}

			// Data block recorded
			blk_num = (blk_num + 1) & 255;

			block_ptr = -1;
		}

		if (data != -1 && block_ptr >= 0)
		{
			if (block_ptr < static_cast<int>(sizeof(block))) block[block_ptr] = static_cast<unsigned char>(data);
			++block_ptr;
		}
	}

	SerialACIA.ClkDivide = previousDivider;
	CSWSeek(0);
}

int csw_data()
{
	int64_t total = 0;
	const int count = SerialACIA.ClkDivide == 64 && csw_state == CSWState::Data ? 4 : 1;
	for (int i = 0; i < count; ++i)
	{
		if (csw_ptr < 0 || static_cast<std::size_t>(csw_ptr) >= csw_buff.size())
		{
			finished = true;
			playedSamples = totalSamples;
			csw_state = CSWState::WaitingForTone;
			csw_pulselen = -1;
			return -1;
		}
		++csw_pulsecount;
		csw_pulselen = ReadPulse(csw_buff, csw_ptr);
		if (!csw_pulselen)
		{
			finished = true;
			csw_state = CSWState::WaitingForTone;
			return -1;
		}
		total += csw_pulselen;
	}
	return static_cast<int>(total / count);
}

static double PulseAt44100()
{
	return csw_pulselen * 44100.0 / sampleRate;
}

/* Called once per sample at the rate specified by the image. */

int CSWPoll()
{
	if (playedSamples < totalSamples) ++playedSamples;
	int ret = -1;

	if (bit_count == -1)
	{
		bit_count = csw_data();

		if (bit_count == -1)
		{
			return ret;
		}
	}

	if (bit_count > 0)
	{
		bit_count--;
		return ret;
	}

	// WriteLog("csw_pulsecount %d, csw_bit %d\n", csw_pulsecount, csw_bit);

	switch (csw_state)
	{
		case CSWState::WaitingForTone:
			if (PulseAt44100() < 13)
			{
				// Count tone pulses
				csw_tonecount++;
				if (csw_tonecount > 20) // Arbitary figure
				{
					// WriteLog("Detected tone at %d\n", csw_pulsecount);
					csw_state = CSWState::Tone;
				}
			}
			else
			{
				csw_tonecount = 0;
			}
			break;

		case CSWState::Tone:
			if (PulseAt44100() > 20)
			{
				// Noise so reset back to wait for tone again
				csw_state = CSWState::WaitingForTone;
				csw_tonecount = 0;
			}
			else if (PulseAt44100() > 13 && PulseAt44100() < 20)
			{
				// Not in tone any more - data start bit
				// WriteLog("Entered data at %d\n", csw_pulsecount);

				if (SerialACIA.ClkDivide == 64)
				{
					// Skip 300 baud data
					csw_data();
					csw_data();
					csw_data();
				}

				bit_count = csw_data(); // Skip next half of wave

				if (SerialACIA.ClkDivide == 64)
				{
					// Skip 300 baud data
					csw_data();
					csw_data();
					csw_data();
				}

				csw_state = CSWState::Data;
				csw_bit = 0;
				csw_byte = 0;
				csw_datastate = CSWDataState::ReceivingData;
			}
			break;

		case CSWState::Data:
			switch (csw_datastate)
			{
				case CSWDataState::ReceivingData:
					bit_count = csw_data(); // Skip next half of wave
					csw_byte >>= 1;

					if (PulseAt44100() > 20)
					{
						// Noisy pulse so reset to tone
						csw_state = CSWState::WaitingForTone;
						csw_tonecount = 0;
						break;
					}
					else if (PulseAt44100() <= 13)
					{
						bit_count += csw_data();
						bit_count += csw_data();
						csw_byte |= 0x80;
					}

					if (++csw_bit == 8)
					{
						ret = csw_byte;
						// WriteLog("Returned data byte of %02x at %d\n", ret, csw_pulsecount);
						csw_datastate = CSWDataState::StopBits;
					}
					break;

				case CSWDataState::StopBits:
					bit_count = csw_data();

					if (PulseAt44100() > 20)
					{
						// Noisy pulse so reset to tone
						csw_state = CSWState::WaitingForTone;
						csw_tonecount = 0;
						break;
					}
					else if (PulseAt44100() <= 13)
					{
						bit_count += csw_data();
						bit_count += csw_data();
					}

					csw_datastate = CSWDataState::ToneOrStartBit; // tone/start bit
					break;

				case CSWDataState::ToneOrStartBit:
					if (PulseAt44100() > 20)
					{
						// Noisy pulse so reset to tone
						csw_state = CSWState::WaitingForTone;
						csw_tonecount = 0;
						break;
					}
					else if (PulseAt44100() <= 13) // Back in tone again
					{
						// WriteLog("Back in tone again at %d\n", csw_pulsecount);
						csw_state = CSWState::WaitingForTone;
						csw_tonecount = 0;
						csw_bit = 0;
					}
					else
					{
						// Start bit
						bit_count = csw_data(); // Skip next half of wave
						csw_bit = 0;
						csw_byte = 0;
						csw_datastate = CSWDataState::ReceivingData;
					}
					break;
			}
			break;

		default:
			break;
	}

	if (CSWAtEnd()) return -1;
	bit_count += csw_data(); // Get next bit

	return ret;
}

void SaveCSWState(FILE *SUEF)
{
	UEFWrite8((unsigned int)csw_state, SUEF);
	UEFWrite8((unsigned int)csw_datastate, SUEF);
	UEFWrite8(csw_bit, SUEF);
	UEFWrite32(csw_pulselen, SUEF);
	UEFWrite32(csw_ptr, SUEF);
	UEFWrite32(csw_byte, SUEF);
	UEFWrite32(bit_count, SUEF);
}

void LoadCSWState(FILE *SUEF)
{
	csw_state = static_cast<CSWState>(UEFRead8(SUEF));
	csw_datastate = static_cast<CSWDataState>(UEFRead8(SUEF));
	csw_bit = UEFRead8(SUEF);
	csw_pulselen = UEFRead32(SUEF);
	csw_ptr = UEFRead32(SUEF);
	csw_byte = UEFRead32(SUEF);
	bit_count = UEFRead32(SUEF);
}
