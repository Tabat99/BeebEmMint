/****************************************************************
BeebEm - BBC Micro and Master 128 Emulator
Copyright (C) 2001  Richard Gellman
Copyright (C) 2005  Greg Cook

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

// WD1770 FDC Disc Support for BeebEm
// Written by Richard Gellman - Feb 2001

#ifdef _WIN32
#include <windows.h>
#else
#include "Host.h"
#endif

#include <cstring>
#include <stdio.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <memory>
#endif
#include <stdlib.h>

#include "Disc1770.h"
#include "6502core.h"
#include "DiscInfo.h"
#ifdef _WIN32
#include "Ext1770.h"
#endif
#include "FileUtils.h"
#include "Log.h"
#ifdef _WIN32
#include "Main.h"
#endif
#include "Sound.h"
#include "SysVia.h"
#include "UefState.h"

// Control/Status Register, Track, Sector, and Data Registers
static unsigned char FormatBuffer[2048];
static unsigned char *FormatPtr;
static unsigned char FormatState = 0;
static unsigned int FormatCount = 0;
static unsigned int FormatSize = 0;
static unsigned char Status = 0;
static unsigned char Data = 0;
static unsigned char Track = 0;
static unsigned char ATrack = 0;
static unsigned char Sector;
static bool HeadDir = true; // Head Movement direction - true to step in, false to step out
static unsigned char FDCommand = 0;
static unsigned char NextFDCommand = 0; // Next FDCommand during spin up/settling periods
static int LoadingCycles = 0; // Spin up/settle counter in CPU Cycles
static int SpinDown[2] = {0, 0}; // Spin down delay per drive
// The following are control bits
static bool UpdateTrack = false;
static bool MultiSect = false;
static const int StepRates[4] = {6, 12, 20, 30}; // Milliseconds
static int StepRate = StepRates[0];
static bool SpinUp = false;
static bool Verify = false;
static bool LightsOn[2] = { false, false };
static bool HeadLoaded[2] = { false,false };
// End of control bits
static int ByteCount = 0;

bool Disc1770Enabled = true;

static FILE *DiscFile[2]; // File handlers for the disc drives 0 and 1
static FILE *CurrentDisc; // Current Disc Handle

static unsigned char ExtControl; // FDC External Control Register
static int CurrentDrive = 0; // FDC Control drive setting
static long HeadPos[2]; // Position of Head on each drive for swapping
static unsigned char CurrentHead[2]; // Current Head on any drive
static int DiscStep[2]; // Single/Double sided disc step
static int DiscStrt[2]; // Single/Double sided disc start
static unsigned int SecSize[2];
#ifndef _WIN32
static int ADFSTracks[2];
static int ADFSSides[2];
#endif

static unsigned char MaxSects[2]; // Maximum sectors per track
static unsigned int DefStart[2]; // Starting point for head 1
static unsigned int TrkLen[2]; // Track Length in bytes
bool DWriteable[2] = { false, false }; // Write Protect

static bool DiskDensity[2];
static bool SelectedDensity;

static unsigned char RotSect = 0; // Sector counter to fool Opus DDOS on read address
bool InvertTR00; // Needed because the bloody stupid watford board inverts the input.

const int SPIN_DOWN_TIME = 4000000; // 2 seconds
const int SETTLE_TIME    = 30000; // 30 milliseconds
const int ONE_REV_TIME   = 500000; // 1 sixth of a second - used for density mismatch
const int SPIN_UP_TIME   = ONE_REV_TIME * 3; // Two Seconds

#define VERIFY_TIME (ONE_REV_TIME / MaxSects[CurrentDrive])
#define BYTE_TIME   (VERIFY_TIME / 256)

// WD1770 registers
const int WD1770_CONTROL_REGISTER = 0;
const int WD1770_STATUS_REGISTER  = 0;
const int WD1770_TRACK_REGISTER   = 1;
const int WD1770_SECTOR_REGISTER  = 2;
const int WD1770_DATA_REGISTER    = 3;

// WD1770 status register bits
const unsigned char WD1770_STATUS_MOTOR_ON         = 0x80;
const unsigned char WD1770_STATUS_WRITE_PROTECT    = 0x40;
const unsigned char WD1770_STATUS_SPIN_UP_COMPLETE = 0x20; // Type I commands
const unsigned char WD1770_STATUS_WRITE_FAULT      = 0x20; // Type II and III writes
const unsigned char WD1770_STATUS_DELETED_DATA     = 0x20; // Type II and III commands
const unsigned char WD1770_STATUS_RECORD_NOT_FOUND = 0x10;
const unsigned char WD1770_STATUS_CRC_ERROR        = 0x08;
const unsigned char WD1770_STATUS_LOST_DATA        = 0x04;
const unsigned char WD1770_STATUS_NOT_TRACK0       = 0x04; // Type I commands
const unsigned char WD1770_STATUS_DATA_REQUEST     = 0x02;
const unsigned char WD1770_STATUS_INDEX            = 0x02; // Type I commands
const unsigned char WD1770_STATUS_BUSY             = 0x01;

// WD1770 commands
const int WD1770_COMMAND_RESTORE         = 0x00; // Type I
const int WD1770_COMMAND_SEEK            = 0x10; // Type I
const int WD1770_COMMAND_STEP            = 0x20; // Type I
const int WD1770_COMMAND_STEP_IN         = 0x40; // Type I
const int WD1770_COMMAND_STEP_OUT        = 0x60; // Type I
const int WD1770_COMMAND_READ_SECTOR     = 0x80; // Type II
const int WD1770_COMMAND_WRITE_SECTOR    = 0xa0; // Type II
const int WD1770_COMMAND_READ_ADDRESS    = 0xc0; // Type III
const int WD1770_COMMAND_READ_TRACK      = 0xe0; // Type III
const int WD1770_COMMAND_WRITE_TRACK     = 0xf0; // Type III
const int WD1770_COMMAND_FORCE_INTERRUPT = 0xd0; // Type IV

const int WD1770_CMD_FLAGS_MULTIPLE_SECTORS      = 0x10; // Type II commands
const int WD1770_CMD_FLAGS_DISABLE_SPIN_UP       = 0x08; // Type II commands
const int WD1770_CMD_FLAGS_ADD_DELAY             = 0x04; // Type II commands
const int WD1770_CMD_FLAGS_UPDATE_TRACK_REGISTER = 0x10; // Type I commands
const int WD1770_CMD_FLAGS_VERIFY                = 0x04; // Type I commands
const int WD1770_CMD_FLAGS_STEP_RATE             = 0x03; // Type I commands

// FDC control register
// See Hardware/Acorn1770/Acorn.cpp
const int DRIVE_CONTROL_SELECT_DRIVE_0 = 0x01;
const int DRIVE_CONTROL_SELECT_DRIVE_1 = 0x02;
const int DRIVE_CONTROL_SELECT_SIDE    = 0x10;
const int DRIVE_CONTROL_SELECT_DENSITY = 0x20;

static bool CurrentDiscOpen()
{
	return CurrentDisc != nullptr;
}

static bool InvalidADFSPosition()
{
#ifndef _WIN32
	return DiscInfo[CurrentDrive].Type == DiscType::ADFS &&
	       (Track >= ADFSTracks[CurrentDrive] || CurrentHead[CurrentDrive] >= ADFSSides[CurrentDrive]);
#else
	return false;
#endif
}

static void FinishWriteWithError(unsigned char Error)
{
	Status &= ~(WD1770_STATUS_BUSY | WD1770_STATUS_DATA_REQUEST);
	Status |= Error;
	NMIStatus |= NMI_FLOPPY;
	FDCommand = 12;
	LoadingCycles = SPIN_DOWN_TIME;
}

// Read 1770 Register. Note - NOT the FDC Control register at &FE24.

unsigned char Read1770Register(int Register) {
	if (!Disc1770Enabled)
		return 0xFF;

	// WriteLog("Disc1770: Read of Register %d - Status is %02X\n", Register, Status);

	// Fool anything reading the Index pulse signal by alternating it on each read.
	if (FDCommand < 6 && FDCommand != 0) {
		Status ^= WD1770_STATUS_INDEX;
	}

	if (Register == WD1770_STATUS_REGISTER) {
		NMIStatus &= ~NMI_FLOPPY;
		return Status;
	}
	else if (Register == WD1770_TRACK_REGISTER) {
		return ATrack;
	}
	else if (Register == WD1770_SECTOR_REGISTER) {
		if (DiscInfo[CurrentDrive].Type == DiscType::IMG || DiscInfo[CurrentDrive].Type == DiscType::DOS)
			return Sector + 1;
		else
			return Sector;
	}
	else if (Register == WD1770_DATA_REGISTER) {
		if (FDCommand > 5)
		{
			Status &= ~WD1770_STATUS_DATA_REQUEST;
			NMIStatus &= ~NMI_FLOPPY;
		}

		return Data;
	}

	return 0;
}

static void SetMotor(int Drive, bool State)
{
	LEDs.FloppyDisc[Drive] = State;

	if (State) {
		Status |= WD1770_STATUS_MOTOR_ON;

		if (DiscDriveSoundEnabled && !HeadLoaded[Drive]) {
			PlaySoundSample(SAMPLE_DRIVE_MOTOR, true);
			PlaySoundSample(SAMPLE_HEAD_LOAD, false);
			HeadLoaded[Drive] = true;
		}
	}
	else {
		StopSoundSample(SAMPLE_DRIVE_MOTOR);
		StopSoundSample(SAMPLE_HEAD_SEEK);

		if (DiscDriveSoundEnabled && HeadLoaded[Drive]) {
			PlaySoundSample(SAMPLE_HEAD_UNLOAD, false);
			HeadLoaded[Drive] = false;
		}
	}
}

// Write 1770 Register - NOT the FDC Control register at &FE24

void Write1770Register(int Register, unsigned char Value) {
	if (!Disc1770Enabled)
		return;

	// WriteLog("Disc1770: Write of %02X to Register %d\n", Value, Register);

	if (Register == WD1770_CONTROL_REGISTER) {
		NMIStatus &= ~NMI_FLOPPY; // reset INTRQ
		// Control Register - can only write if current drive is open
		// Changed, now command returns errors if no disc inserted
		const unsigned char ComBits = Value & 0xf0;
		const unsigned char HComBits = Value & 0xe0;

		if (HComBits < WD1770_COMMAND_READ_SECTOR) {
			// Type 1 Command
			Status |= WD1770_STATUS_BUSY;
			Status &= ~(WD1770_STATUS_RECORD_NOT_FOUND |
			            WD1770_STATUS_CRC_ERROR);

			if (HComBits == WD1770_COMMAND_STEP_IN) {
				FDCommand = 4;
				HeadDir = true;
				UpdateTrack = (Value & WD1770_CMD_FLAGS_UPDATE_TRACK_REGISTER) != 0;
			}
			else if (HComBits == WD1770_COMMAND_STEP_OUT) {
				FDCommand = 5;
				HeadDir = false;
				UpdateTrack = (Value & WD1770_CMD_FLAGS_UPDATE_TRACK_REGISTER) != 0;
			}
			else if (HComBits == WD1770_COMMAND_STEP) {
				FDCommand = 3;
				UpdateTrack = (Value & WD1770_CMD_FLAGS_UPDATE_TRACK_REGISTER) != 0;
			}
			else if (ComBits == WD1770_COMMAND_SEEK) {
				FDCommand = 2; // Seek
			}
			else if (ComBits == WD1770_COMMAND_RESTORE) {
				// Restore (Seek to Track 00)
				FDCommand = 1;
			}

			if (FDCommand < 6) {
				Status &= ~WD1770_STATUS_SPIN_UP_COMPLETE;
				Status |= WD1770_STATUS_BUSY;

				// Now set some control bits for Type 1 Commands
				SpinUp = (Value & WD1770_CMD_FLAGS_DISABLE_SPIN_UP) != 0;
				Verify = (Value & WD1770_CMD_FLAGS_VERIFY) != 0;
				StepRate = StepRates[Value & WD1770_CMD_FLAGS_STEP_RATE]; // Make sure the step rate time is added to the delay time.

				if (!(Status & WD1770_STATUS_MOTOR_ON)) {
					NextFDCommand = FDCommand;
					FDCommand = 11; /* Spin-Up delay */
					LoadingCycles = SPIN_UP_TIME;
					//if (!SpinUp) LoadingCycles=ONE_REV_TIME;
					SetMotor(CurrentDrive, true);
				}
				else {
					LoadingCycles = ONE_REV_TIME;
				}
			}
		}

		int SectorCycles = 0; // Number of cycles to wait for sector to come round

		if (CurrentDiscOpen() && Sector > (RotSect + 1))
			SectorCycles = (ONE_REV_TIME / MaxSects[CurrentDrive]) * ((RotSect + 1) - Sector);

		if (HComBits == WD1770_COMMAND_READ_SECTOR) {
			RotSect = Sector;
			Status |= WD1770_STATUS_BUSY;
			FDCommand = 8;
			MultiSect = (Value & WD1770_CMD_FLAGS_MULTIPLE_SECTORS) != 0;
			Status &= ~WD1770_STATUS_DATA_REQUEST;
		}
		else if (HComBits == WD1770_COMMAND_WRITE_SECTOR) {
			RotSect = Sector;
			Status |= WD1770_STATUS_BUSY;
			FDCommand = 9;
			Status &= ~(WD1770_STATUS_WRITE_PROTECT | WD1770_STATUS_WRITE_FAULT |
			            WD1770_STATUS_RECORD_NOT_FOUND | WD1770_STATUS_CRC_ERROR |
			            WD1770_STATUS_LOST_DATA);
			MultiSect = (Value & WD1770_CMD_FLAGS_MULTIPLE_SECTORS) != 0;
		}
//		else if (ComBits == WD1770_COMMAND_READ_TRACK) { // Not implemented yet
//			Sector = 0;
//			Track = Data;
//			RotSect = Sector;
//			FDCommand = 20;
//			MultiSect = true;
//			Status &= ~WD1770_STATUS_DATA_REQUEST;
//		}
		else if (ComBits == WD1770_COMMAND_WRITE_TRACK) {
			Sector = 0;
			RotSect=Sector;
			Status |= WD1770_STATUS_BUSY;
			FDCommand = 21;
			Status &= ~(WD1770_STATUS_WRITE_PROTECT | WD1770_STATUS_WRITE_FAULT |
			            WD1770_STATUS_RECORD_NOT_FOUND | WD1770_STATUS_CRC_ERROR |
			            WD1770_STATUS_LOST_DATA | WD1770_STATUS_DATA_REQUEST);
		}
		else if (ComBits == WD1770_COMMAND_FORCE_INTERRUPT) {
			if (FDCommand != 0) {
				Status &= ~WD1770_STATUS_BUSY;
			}
			else {
				Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
				            WD1770_STATUS_RECORD_NOT_FOUND |
				            WD1770_STATUS_CRC_ERROR |
				            WD1770_STATUS_DATA_REQUEST |
				            WD1770_STATUS_BUSY);
			}
			FDCommand = 12;
			LoadingCycles = 4000000;
			NextFDCommand = 0; // just in case

			// If this isn't done, the stupid Opus DDOS tries to use the last
			// byte of the last sector read in as a Track number for a seek command.
			Data = 0;

			if (Value & 0xf) {
				NMIStatus |= NMI_FLOPPY;
			}
		}
		else if (ComBits == WD1770_COMMAND_READ_ADDRESS) {
			FDCommand = 14;
			Status |= WD1770_STATUS_BUSY;
			ByteCount = 6;
			if (!(Status & WD1770_STATUS_MOTOR_ON)) {
				NextFDCommand = FDCommand;
				FDCommand = 11; // Spin-Up delay
				LoadingCycles = SPIN_UP_TIME;
				//if (!SpinUp) LoadingCycles=ONE_REV_TIME; // Make it two seconds instead of one
				SetMotor(CurrentDrive, true);
			}
			else {
				LoadingCycles = SectorCycles;
			}

			if (DiskDensity[CurrentDrive] != SelectedDensity) {
				// Density mismatch
				FDCommand = 13; // "Confusion spin"
				SetMotor(CurrentDrive, true);
				Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
				            WD1770_STATUS_RECORD_NOT_FOUND |
				            WD1770_STATUS_CRC_ERROR);
				Status |= WD1770_STATUS_BUSY;
				LoadingCycles = ONE_REV_TIME;
			}
		}

		if (FDCommand == 8 || FDCommand == 9) {
			Status &= ~WD1770_STATUS_DATA_REQUEST;

			// Now set some control bits for Type 2 Commands
			SpinUp = (Value & WD1770_CMD_FLAGS_DISABLE_SPIN_UP) != 0;
			Verify = (Value & WD1770_CMD_FLAGS_VERIFY) != 0;

			if (!(Status & WD1770_STATUS_MOTOR_ON)) {
				NextFDCommand = FDCommand;
				FDCommand = 11; // Spin-Up delay
				LoadingCycles = SPIN_UP_TIME;
				//if (SpinUp) LoadingCycles=ONE_REV_TIME;
				SetMotor(CurrentDrive, true);
			}
			else {
				LoadingCycles = SectorCycles;
			}

			LoadingCycles += BYTE_TIME;

			if (DiskDensity[CurrentDrive] != SelectedDensity) {
				// Density mismatch
				FDCommand = 13; // "Confusion spin"
				SetMotor(CurrentDrive, true);
				Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
				            WD1770_STATUS_RECORD_NOT_FOUND |
				            WD1770_STATUS_CRC_ERROR);
				Status |= WD1770_STATUS_BUSY;
				LoadingCycles = ONE_REV_TIME;
			}
		}
	}
	else if (Register == WD1770_TRACK_REGISTER) {
		Track = Value;
		ATrack = Value;
	}
	else if (Register == WD1770_SECTOR_REGISTER) {
		if (DiscInfo[CurrentDrive].Type == DiscType::IMG || DiscInfo[CurrentDrive].Type == DiscType::DOS)
			Sector = Value - 1;
		else
			Sector = Value;
	}
	else if (Register == WD1770_DATA_REGISTER) {
		Data = Value;

		if (FDCommand > 5) {
			Status &= ~WD1770_STATUS_DATA_REQUEST;
			NMIStatus &= ~NMI_FLOPPY;
		}
	}
}

static void UpdateTR00Status()
{
	bool Track0 = (Track == 0);

	if (InvertTR00) {
		Track0 = !Track0;
	}

	if (Track0) {
		Status &= ~WD1770_STATUS_NOT_TRACK0;
	}
	else {
		Status |= WD1770_STATUS_NOT_TRACK0;
	}
}


// This function is called from the 6502core to enable the chip to do stuff
// in the background.

void Poll1770(int NCycles) {
	for (int i = 0; i < 2; i++) {
		if (LightsOn[i]) {
			SpinDown[i] -= NCycles;
			if (SpinDown[i] <= 0) {
				SetMotor(i, false);
				LightsOn[i] = false;
				if (!LightsOn[0] && !LightsOn[1]) {
					Status &= ~WD1770_STATUS_MOTOR_ON;
				}
			}
		}
	}

	if ((Status & WD1770_STATUS_BUSY) && !NMILock) {
		if (FDCommand < 6 && CurrentDiscOpen() &&
		    (DiscInfo[CurrentDrive].Type == DiscType::SSD && !DiscInfo[CurrentDrive].DoubleSidedSSD && CurrentHead[CurrentDrive] == 1)) {
			// Single sided disk, disc not ready
			Status &= ~WD1770_STATUS_BUSY;
			Status |= WD1770_STATUS_RECORD_NOT_FOUND;
			NMIStatus |= NMI_FLOPPY;
			FDCommand = 12;
			return;
		}

		if (FDCommand < 6 && CurrentDiscOpen()) {
			int TracksPassed = 0; // Holds the number of tracks passed over by the head during seek
			unsigned char OldTrack = (Track >= 80 ? 0 : Track);
			// Seek type commands
			Status &= ~(WD1770_STATUS_RECORD_NOT_FOUND |
			            WD1770_STATUS_CRC_ERROR);

			if (FDCommand == 1) {
				// Restore
				fseek(CurrentDisc, DiscStrt[CurrentDrive], SEEK_SET);
				Track = 0;
			}
			else if (FDCommand == 2) {
				// Seek
				fseek(CurrentDisc, DiscStrt[CurrentDrive] + (DiscStep[CurrentDrive] * Data), SEEK_SET);
				Track = Data;
			}
			else if (FDCommand == 4) {
				// Step In
				HeadDir = true;
				fseek(CurrentDisc, DiscStep[CurrentDrive], SEEK_CUR);
				Track++;
			}
			else if (FDCommand == 5) {
				// Step Out
				HeadDir = false;
				fseek(CurrentDisc, -DiscStep[CurrentDrive], SEEK_CUR);
				Track--;
			}
			else if (FDCommand == 3) {
				// Step
				fseek(CurrentDisc, HeadDir ? DiscStep[CurrentDrive] : -DiscStep[CurrentDrive], SEEK_CUR);
				Track = HeadDir ? Track + 1 : Track - 1;
			}

			if (UpdateTrack || FDCommand < 3) ATrack = Track;
			FDCommand = 15;
			NextFDCommand = 0;
			UpdateTrack = false; // This following bit calculates stepping time
			if (Track >= OldTrack) {
				TracksPassed = Track - OldTrack;
			}
			else {
				TracksPassed = OldTrack - Track;
			}
			OldTrack = Track;
			RotSect = 0;
			// Add track * (steprate * 1000) to LoadingCycles
			LoadingCycles = TracksPassed * (StepRate * 1000);
			LoadingCycles += Verify ? VERIFY_TIME : 0;

			if (DiscDriveSoundEnabled) {
				if (TracksPassed > 1) {
					PlaySoundSample(SAMPLE_HEAD_SEEK, true);
					LoadingCycles = TracksPassed * SAMPLE_HEAD_SEEK_CYCLES_PER_TRACK;
				}
				else if (TracksPassed == 1) {
					PlaySoundSample(SAMPLE_HEAD_STEP, false);
					LoadingCycles = SAMPLE_HEAD_STEP_CYCLES;
				}
			}
			return;
		}

		if (FDCommand == 15) {
			LoadingCycles -= NCycles;
			if (LoadingCycles <= 0) {
				StopSoundSample(SAMPLE_HEAD_SEEK);
				LoadingCycles = SPIN_DOWN_TIME;
				FDCommand = 12;
				NMIStatus |= NMI_FLOPPY;

				UpdateTR00Status();

				Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
				            WD1770_STATUS_BUSY);
			}
			return;
		}

		if (FDCommand < 6 && !CurrentDiscOpen()) {
			// Disc not ready, return seek error.
			Status &= ~WD1770_STATUS_BUSY;
			Status |= WD1770_STATUS_RECORD_NOT_FOUND;
			NMIStatus |= NMI_FLOPPY;
			FDCommand = 12;
			return;
		}

		if (FDCommand == 6) { // Read
			LoadingCycles -= NCycles;

			if (LoadingCycles > 0) {
				return;
			}

			if (!(Status & WD1770_STATUS_DATA_REQUEST)) {
				NextFDCommand = 0;
				Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
				            WD1770_STATUS_RECORD_NOT_FOUND |
				            WD1770_STATUS_CRC_ERROR |
				            WD1770_STATUS_LOST_DATA);

				ByteCount--;
				// If reading a single sector, and ByteCount== :-
				// 256..1: read + DRQ (256x)
				//      0: INTRQ + rotate disc
				// If reading multiple sectors, and ByteCount== :-
				// 256..2: read + DRQ (255x)
				//      1: read + DRQ + rotate disc + go back to 256
				if (ByteCount > 0)
				{
					int Value = fgetc(CurrentDisc);
#ifndef _WIN32
					// Short old-map images omit trailing empty sectors.
					if (Value == EOF && feof(CurrentDisc) &&
					    DiscInfo[CurrentDrive].Type == DiscType::ADFS)
						Value = 0;
#endif
					if (Value != EOF)
					{
						Data = (unsigned char)Value;
						Status |= WD1770_STATUS_DATA_REQUEST;
						NMIStatus |= NMI_FLOPPY;
					}
				}

				if (ByteCount == 1 && Sector == MaxSects[CurrentDrive])
					MultiSect = false;

				if (ByteCount == 0 || (ByteCount == 1 && MultiSect)) {
					RotSect++;

					if (RotSect > MaxSects[CurrentDrive]) {
						RotSect = 0;
					}
				}

				if (ByteCount == 0 && !MultiSect) {
					// End of sector
					Status &= ~(WD1770_STATUS_DATA_REQUEST |
					            WD1770_STATUS_BUSY);
					NMIStatus |= NMI_FLOPPY;
					fseek(CurrentDisc, HeadPos[CurrentDrive], SEEK_SET);
					FDCommand = 10;
				}

				if (ByteCount == 1 && MultiSect) {
					ByteCount = SecSize[CurrentDrive] + 1;
					Sector++;

					if (Sector == MaxSects[CurrentDrive]) {
						MultiSect = false;
						// Sector = 0;
					}
				}

				LoadingCycles = BYTE_TIME; // Slow down the read a bit :)

				// Reset shift state if it was set by Run Disc
				if (mainWin->m_ShiftBooted) {
					mainWin->m_ShiftBooted = false;
					BeebKeyUp(0, 0);
				}
			}

			return;
		}

		if (FDCommand == 7 && DWriteable[CurrentDrive]) { // Write
			LoadingCycles -= NCycles;

			if (LoadingCycles > 0) {
				return;
			}

			if (!(Status & WD1770_STATUS_DATA_REQUEST)) {
				// DRQ already issued and answered
				NextFDCommand = 0;
				Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
				            WD1770_STATUS_RECORD_NOT_FOUND |
				            WD1770_STATUS_CRC_ERROR |
				            WD1770_STATUS_LOST_DATA);

				ByteCount--;
				// If writing a single sector, and ByteCount== :-
				// 256..2: write + next DRQ (255x)
				//      1: write + INTRQ + rotate disc
				// If writing multiple sectors, and ByteCount== :-
				// 256..2: write + next DRQ (255x)
				//      1: write + next DRQ + rotate disc + go back to 256
				if (fputc(Data, CurrentDisc) == EOF ||
				    (ByteCount <= 1 && fflush(CurrentDisc) != 0)) {
					FinishWriteWithError(WD1770_STATUS_WRITE_FAULT);
					return;
				}

				if (ByteCount == 1 && Sector == MaxSects[CurrentDrive])
					MultiSect = false;

				if (ByteCount > 1 || MultiSect) {
					Status |= WD1770_STATUS_DATA_REQUEST;
					NMIStatus |= NMI_FLOPPY;
				}

				if (ByteCount <= 1) {
					RotSect++;

					if (RotSect > MaxSects[CurrentDrive]) {
						RotSect = 0;
					}
				}

				if (ByteCount <= 1 && !MultiSect) {
					Status &= ~(WD1770_STATUS_DATA_REQUEST |
					            WD1770_STATUS_BUSY);
					NMIStatus |= NMI_FLOPPY;
					fseek(CurrentDisc, HeadPos[CurrentDrive], SEEK_SET);
					FDCommand = 10;
				}

				if (ByteCount <= 1 && MultiSect) {
					ByteCount = SecSize[CurrentDrive] + 1;
					Sector++;
				}

				LoadingCycles = BYTE_TIME; // Bit longer for a write
			}

			return;
		}

		if (FDCommand == 7 && !DWriteable[CurrentDrive]) {
			FinishWriteWithError(WD1770_STATUS_WRITE_PROTECT);
			return;
		}

		if (FDCommand >= 8 && CurrentDiscOpen() && FDCommand <= 10) { // Read/Write Prepare
			Status |= WD1770_STATUS_BUSY;
			Status &= ~(WD1770_STATUS_WRITE_PROTECT |
			            WD1770_STATUS_SPIN_UP_COMPLETE |
			            WD1770_STATUS_LOST_DATA);
			ByteCount = SecSize[CurrentDrive] + 1;
			HeadPos[CurrentDrive] = ftell(CurrentDisc);
			LoadingCycles = 45;
			const long Offset = DiscStrt[CurrentDrive] + DiscStep[CurrentDrive] * Track +
			                    Sector * SecSize[CurrentDrive];
			if (FDCommand == 9 && !DWriteable[CurrentDrive]) {
				FinishWriteWithError(WD1770_STATUS_WRITE_PROTECT);
				return;
			}
			const auto Type = DiscInfo[CurrentDrive].Type;
			if (FDCommand != 10 && (InvalidADFSPosition() ||
			    (Type == DiscType::ADFS && Sector > MaxSects[CurrentDrive]))) {
				FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
				return;
			}
			if (FDCommand == 9 && (Sector > MaxSects[CurrentDrive] ||
			    ((Type == DiscType::SSD || Type == DiscType::DSD) && Track >= 80))) {
				FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
				return;
			}
			if (fseek(CurrentDisc, Offset, SEEK_SET) != 0) {
				FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
				return;
			}
		}

		if (FDCommand >= 8 && !CurrentDiscOpen() && FDCommand <= 9) {
			Status &= ~WD1770_STATUS_BUSY;
			Status |= WD1770_STATUS_RECORD_NOT_FOUND;
			NMIStatus |= NMI_FLOPPY;
			FDCommand = 0;
		}

		if (FDCommand == 8 && CurrentDiscOpen()) FDCommand = 6;

		if (FDCommand == 9 && CurrentDiscOpen()) {
			Status |= WD1770_STATUS_DATA_REQUEST;
			NMIStatus |= NMI_FLOPPY;
			FDCommand = 7;
		}
	}

// Not implemented Read Track yet, perhaps don't really need it

//	if (FDCommand == 22) { // Read Track
//		LoadingCycles -= NCycles; if (LoadingCycles>0) return;
//		if ((dStatus & 2)==0) {
//			NextFDCommand = 0;
//			ResetStatus(4); ResetStatus(5); ResetStatus(3); ResetStatus(2);
//			if (!feof(CurrentDisc)) { Data=fgetc(CurrentDisc); SetStatus(1); NMIStatus |= 1 << nmi_floppy; } // DRQ
//			dByteCount--;
//			if (dByteCount==0) RotSect++; if (RotSect>MaxSects[CurrentDrive]) RotSect=0;
//			if (dByteCount == 0 && !MultiSect) { ResetStatus(0); NMIStatus |= 1 << nmi_floppy; fseek(CurrentDisc, HeadPos[CurrentDrive], SEEK_SET); FDCommand = 10; } // End of sector
//			if (dByteCount == 0 && MultiSect) {
//				dByteCount = 257; Sector++;
//				if (Sector == MaxSects[CurrentDrive]) { MultiSect = false; /* Sector = 0; */ }
//			}
//			LoadingCycles = BYTE_TIME; // Slow down the read a bit :)
//		}
//		return;
//	}

	if (FDCommand == 23 && DWriteable[CurrentDrive]) { // Write Track
		LoadingCycles -= NCycles;
		if (LoadingCycles > 0) {
			return;
		}

		if (!(Status & WD1770_STATUS_DATA_REQUEST)) {

			// if (ByteCount == 0)
			//	WriteLog("Formatting Track %d, Sector %d\n", Track, Sector);

			NextFDCommand = 0;
			Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
			            WD1770_STATUS_RECORD_NOT_FOUND |
			            WD1770_STATUS_CRC_ERROR |
			            WD1770_STATUS_LOST_DATA);
			Status |= WD1770_STATUS_DATA_REQUEST;
			NMIStatus |= NMI_FLOPPY;

			switch (FormatState)
			{
				case 0x00:
					FormatPtr = FormatBuffer;
					*FormatPtr++ = Data;
					FormatState++;
					break;

				case 0x01:
					if (FormatPtr == FormatBuffer + sizeof(FormatBuffer)) {
						FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
						return;
					}
					*FormatPtr++ = Data;

					if (Data == 0xfb) // Data Marker
					{
						FormatState++;
						FormatCount = 0;
						FormatSize = 256; // Assume default
						const auto* marker = static_cast<const unsigned char*>(
						    std::memchr(FormatBuffer, 0xfe, FormatPtr - FormatBuffer));
						if (!marker || FormatPtr - marker < 6) {
							FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
							return;
						}
						const auto* ptr = marker + 1;
						const auto Type = DiscInfo[CurrentDrive].Type;
						if ((Type == DiscType::SSD || Type == DiscType::DSD || Type == DiscType::ADFS) &&
						    ptr[3] != 1) {
							FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
							return;
						}

						switch (ptr[3])
						{
							case 0:
								FormatSize = 128;
								break;

							case 1:
								FormatSize = 256;
								break;

							case 2:
								FormatSize = 512;
								MaxSects[CurrentDrive] = 8;
								SecSize[CurrentDrive] = 512;
								DiskDensity[CurrentDrive] = 0;
								DiscStep[CurrentDrive] = 512 * 9 * 2;
								DiscStrt[CurrentDrive] = ptr[1] * 512 * 9; // Head number 0 or 1
								DefStart[CurrentDrive] = 512 * 9;
								TrkLen[CurrentDrive] = 512 * 9;
								DiscInfo[CurrentDrive].Type = DiscType::DOS;
								break;

							case 3:
								FormatSize = 1024;
								MaxSects[CurrentDrive] = 4;
								SecSize[CurrentDrive] = 1024;
								DiskDensity[CurrentDrive] = 0;
								DiscStep[CurrentDrive] = 1024 * 5 * 2;
								DiscStrt[CurrentDrive] = ptr[1] * 1024 * 5; // Head number 0 or 1
								DefStart[CurrentDrive] = 1024 * 5;
								TrkLen[CurrentDrive] = 1024 * 5;
								DiscInfo[CurrentDrive].Type = DiscType::IMG;
								break;
						}
					}
					break;

				case 0x02: // Sector contents
					if (FormatCount < FormatSize)
					{
						if (fputc(Data, CurrentDisc) == EOF) {
							FinishWriteWithError(WD1770_STATUS_WRITE_FAULT);
							return;
						}
						FormatCount++;
					}
					else
					{
						if (fflush(CurrentDisc) != 0) {
							FinishWriteWithError(WD1770_STATUS_WRITE_FAULT);
							return;
						}
						FormatState++;
						FormatCount = 0;
						Sector++;

						if (Sector > MaxSects[CurrentDrive])
						{
							Status &= ~(WD1770_STATUS_DATA_REQUEST |
							            WD1770_STATUS_BUSY);
							NMIStatus |= NMI_FLOPPY;
							fseek(CurrentDisc, HeadPos[CurrentDrive], SEEK_SET);
							FDCommand = 10;
						}
					}
					break;

				case 0x03: // 0xF7 - write CRC
					FormatState = 0;
					break;
			}

			LoadingCycles = BYTE_TIME; // Bit longer for a write
		}
		return;
	}

	if (FDCommand == 23 && !DWriteable[CurrentDrive]) {
		FinishWriteWithError(WD1770_STATUS_WRITE_PROTECT);
		return;
	}

	if (FDCommand >= 20 && CurrentDiscOpen() && FDCommand <= 21) { // Read/Write Track Prepare
		Status |= WD1770_STATUS_BUSY;
		Status &= ~(WD1770_STATUS_WRITE_PROTECT |
		            WD1770_STATUS_SPIN_UP_COMPLETE |
		            WD1770_STATUS_LOST_DATA);
		LoadingCycles = 45;
		if (FDCommand == 21 && !DWriteable[CurrentDrive]) {
			FinishWriteWithError(WD1770_STATUS_WRITE_PROTECT);
			return;
		}
		const auto Type = DiscInfo[CurrentDrive].Type;
		if (InvalidADFSPosition() || ((Type == DiscType::SSD || Type == DiscType::DSD) && Track >= 80) ||
		    fseek(CurrentDisc, DiscStrt[CurrentDrive] + DiscStep[CurrentDrive] * Track, SEEK_SET) != 0) {
			FinishWriteWithError(WD1770_STATUS_RECORD_NOT_FOUND);
			return;
		}
		Sector = 0;
		ByteCount = 0;
		HeadPos[CurrentDrive] = ftell(CurrentDisc);
		// WriteLog("Read/Write Track Prepare - Disc = %d, Track = %d\n", CurrentDrive, Track);
	}

	if (FDCommand >= 20 && !CurrentDiscOpen() && FDCommand <= 21) {
		// WriteLog("ResetStatus(0) Here 8\n");
		Status &= ~WD1770_STATUS_BUSY;
		Status |= WD1770_STATUS_RECORD_NOT_FOUND;
		NMIStatus |= NMI_FLOPPY;
		FDCommand = 0;
	}

	if (FDCommand == 20 && CurrentDiscOpen()) {
		FDCommand = 22;
	}

	if (FDCommand == 21 && CurrentDiscOpen()) {
		FDCommand = 23;
		FormatState = 0;
		Status |= WD1770_STATUS_DATA_REQUEST;
		NMIStatus |= NMI_FLOPPY;
	}

	if (FDCommand == 10)
	{
		Status &= ~(WD1770_STATUS_WRITE_PROTECT |
		            WD1770_STATUS_SPIN_UP_COMPLETE |
		            WD1770_STATUS_RECORD_NOT_FOUND |
		            WD1770_STATUS_BUSY);

		if (NextFDCommand == 255)
		{
			// Error during access
			UpdateTR00Status();

			Status |= WD1770_STATUS_RECORD_NOT_FOUND;
			Status &= ~WD1770_STATUS_CRC_ERROR;

		}

		NMIStatus |= NMI_FLOPPY;
		FDCommand = 12;
		LoadingCycles = SPIN_DOWN_TIME; // Spin-down delay
		return;
	}

	if (FDCommand == 11) {
		// Spin-up Delay
		LoadingCycles -= NCycles;
		if (LoadingCycles <= 0) {
			FDCommand = NextFDCommand;
			if (NextFDCommand < 6) {
				Status |= WD1770_STATUS_SPIN_UP_COMPLETE;
			}
			else {
				Status &= ~WD1770_STATUS_SPIN_UP_COMPLETE;
			}
		}
		return;
	}

	if (FDCommand == 12) {
		// Spin Down delay
		if (Verify) LoadingCycles += SETTLE_TIME;
		LightsOn[CurrentDrive] = true;
		SpinDown[CurrentDrive] = SPIN_DOWN_TIME;
		RotSect = 0;
		FDCommand = 0;
		Status &= ~WD1770_STATUS_BUSY;
		return;
	}

	if (FDCommand == 13) {
		// Confusion spin
		LoadingCycles -= NCycles;

		if (LoadingCycles < 2000 && !(Status & WD1770_STATUS_SPIN_UP_COMPLETE)) {
			// Complete spin-up, but continuing whirring
			Status |= WD1770_STATUS_SPIN_UP_COMPLETE;
		}

		if (LoadingCycles <= 0)
		{
			// Go to spin down, but report error.
			FDCommand = 10;
			NextFDCommand = 255;
		}

		SpinDown[CurrentDrive] = SPIN_DOWN_TIME;
		LightsOn[CurrentDrive] = true;
		return;
	}

	if (FDCommand == 14) {
		// Read Address - just 6 bytes
		LoadingCycles -= NCycles;
		if (LoadingCycles > 0) {
			return;
		}

		if (!(Status & WD1770_STATUS_DATA_REQUEST)) {
			NextFDCommand = 0;
			Status &= ~(WD1770_STATUS_SPIN_UP_COMPLETE |
			            WD1770_STATUS_RECORD_NOT_FOUND |
			            WD1770_STATUS_CRC_ERROR |
			            WD1770_STATUS_LOST_DATA);

			if (ByteCount == 6) {
				Data = Track;
			}
			else if (ByteCount == 5) {
				Data = CurrentHead[CurrentDrive];
			}
			else if (ByteCount == 4) {
				Data = RotSect + 1;
			}
			else if (ByteCount == 3) {
				if (DiscInfo[CurrentDrive].Type == DiscType::SSD)  Data = 1; // 256
				if (DiscInfo[CurrentDrive].Type == DiscType::DSD)  Data = 1; // 256
				if (DiscInfo[CurrentDrive].Type == DiscType::ADFS) Data = 1; // 256
				if (DiscInfo[CurrentDrive].Type == DiscType::IMG)  Data = 3; // 1024
				if (DiscInfo[CurrentDrive].Type == DiscType::DOS)  Data = 2; // 512
			}
			else if (ByteCount == 2) {
				Data = 0;
			}
			else if (ByteCount == 1) {
				Data = 0;
			}
			else if (ByteCount == 0) {
				FDCommand = 0;
				Status &= ~WD1770_STATUS_BUSY;
				RotSect++;
				if (RotSect == MaxSects[CurrentDrive] + 1) {
					RotSect = 0;
				}
				FDCommand = 10;
				return;
			}

			Status |= WD1770_STATUS_DATA_REQUEST;
			ByteCount--;
			NMIStatus |= NMI_FLOPPY;
			LoadingCycles = BYTE_TIME; // Slow down the read a bit :)
		}

		return;
	}
}

static unsigned char GetMaxSectors(DiscType Type)
{
	switch (Type)
	{
		case DiscType::SSD:
		case DiscType::DSD:
		default:
			return 9;

		case DiscType::ADFS:
			return 15;

		case DiscType::IMG:
			return 4;

		case DiscType::DOS:
			return 8;
	}
}

#ifndef _WIN32
static int ADFSImageSectors(FILE* Image)
{
	constexpr long SectorSize = 256;
	constexpr long MinimumSize = 7 * SectorSize; // Old map and root directory.
	if (fseek(Image, 0, SEEK_END) != 0) return 0;
	const long Length = ftell(Image);
	if (Length < MinimumSize || Length % SectorSize != 0 ||
	    fseek(Image, 0xfc, SEEK_SET) != 0) return 0;

	unsigned char MapSize[3];
	if (fread(MapSize, 1, sizeof(MapSize), Image) != sizeof(MapSize) ||
	    fseek(Image, 0, SEEK_SET) != 0) return 0;
	const int Sectors = MapSize[0] | (MapSize[1] << 8) | (MapSize[2] << 16);
	if ((Sectors == 640 || Sectors == 1280 || Sectors == 2560) &&
	    Length <= Sectors * SectorSize)
		return Sectors;
	// The DOS Plus boot disc has an ADFS L image with a larger size
	// recorded in its map. Check its old-map root before using the geometry.
	if (Length == 2560 * SectorSize && Sectors == 2720) {
		char rootId[4];
		if (fseek(Image, 2 * SectorSize + 1, SEEK_SET) == 0 &&
		    fread(rootId, 1, sizeof(rootId), Image) == sizeof(rootId) &&
		    memcmp(rootId, "Hugo", sizeof(rootId)) == 0)
			return 2560;
	}
	return 0;
}

static bool IsMaster512DiscImage(FILE* Image)
{
	struct stat info;
	return fstat(fileno(Image), &info) == 0 && info.st_size == 80 * 2 * 5 * 1024;
}
#endif

static void Attach1770Disc(FILE* replacement, const char* FileName, int Drive, DiscType Type,
                           bool Writable, int ADFSSectors)
{
	Close1770Disc(Drive);
	DiscFile[Drive] = replacement;
	if (Drive == CurrentDrive) CurrentDisc = replacement;
	DWriteable[Drive] = Writable;
	DiscInfo[Drive].DoubleSidedSSD = Type == DiscType::SSD && IsDoubleSidedSSD(FileName, replacement);

	// if (discType = DiscType::SSD) CurrentHead[Drive]=0;
	// Feb 14th 2001 - Valentines Day - Bah Humbug - ADFS Support added here
	if (Type == DiscType::SSD)
	{
		if (DiscInfo[Drive].DoubleSidedSSD)
		{
			SecSize[Drive] = 256;
			DiskDensity[Drive] = 1;
			DiscStep[Drive] = 256 * 10;
			DiscStrt[Drive] = CurrentHead[Drive] * 80 * 10 * 256;
			DefStart[Drive] = 80 * 10 * 256;
			TrkLen[Drive] = 256 * 10;
		}
		else
		{
			SecSize[Drive] = 256;
			DiskDensity[Drive] = 1;
			DiscStep[Drive] = 256 * 10;
			DiscStrt[Drive] = 0;
			DefStart[Drive] = 80 * 10 * 256;
			TrkLen[Drive] = 256 * 10;
		}
	}
	else if (Type == DiscType::DSD)
	{
		SecSize[Drive] = 256;
		DiskDensity[Drive] = 1;
		DiscStep[Drive] = 256 * 10 * 2;
		DiscStrt[Drive] = CurrentHead[Drive] * 256 * 10;
		DefStart[Drive] = 256 * 10;
		TrkLen[Drive] = 256 * 10;
	}
	else if (Type == DiscType::IMG)
	{
		SecSize[Drive] = 1024;
		DiskDensity[Drive] = 0;
		DiscStep[Drive] = 1024 * 5 * 2;
		DiscStrt[Drive] = CurrentHead[Drive] * 1024 * 5;
		DefStart[Drive] = 1024 * 5;
		TrkLen[Drive] = 1024 * 5;
	}
	else if (Type == DiscType::DOS)
	{
		SecSize[Drive] = 512;
		DiskDensity[Drive] = 0;
		DiscStep[Drive] = 512 * 9 * 2;
		DiscStrt[Drive] = CurrentHead[Drive] * 512 * 9;
		DefStart[Drive] = 512 * 9;
		TrkLen[Drive] = 512 * 9;
	}
	else if (Type == DiscType::ADFS)
	{
		SecSize[Drive] = 256;
		DiskDensity[Drive] = 0;
#ifndef _WIN32
		ADFSSides[Drive] = ADFSSectors == 2560 ? 2 : 1;
		ADFSTracks[Drive] = ADFSSectors / ADFSSides[Drive] / 16;
		TrkLen[Drive] = 256 * 16;
		DiscStep[Drive] = TrkLen[Drive] * ADFSSides[Drive];
		DefStart[Drive] = ADFSSides[Drive] == 2 ? TrkLen[Drive] : 0;
		DiscStrt[Drive] = CurrentHead[Drive] * DefStart[Drive];
#else
		DiscStep[Drive] = 256 * 16 * 2; // Assume interleaved
		DiscStrt[Drive] = CurrentHead[Drive] * 4096;
		DefStart[Drive] = 4096;
		TrkLen[Drive] = 256 * 16;

		// Get file length
		fseek(replacement, 0, SEEK_END);
		long FileLength = ftell(replacement);
		fseek(replacement, 0, SEEK_SET);

		long NumSectors = FileLength / 256;

		// This is a quick check to see what type of disc the ADFS disc is.
		// Bytes 0xfc - 0xfe is the total number of sectors.
		// In an ADFS L disc, this is 0xa00 (160 Tracks)
		// for and ADFS M disc, this is 0x500 (80 Tracks)
		// and for the dreaded ADFS S disc, this is 0x280
		fseek(replacement, 0xfc, SEEK_SET);
		long TotalSectors = fgetc(replacement);
		TotalSectors |= fgetc(replacement) << 8;
		TotalSectors |= fgetc(replacement) << 16;
		fseek(replacement, 0, SEEK_SET);

		// Hack to fix PIAS-ADFS_E.adf that misreports the total number of
		// sectors
		if (FileLength == 327680 && TotalSectors > NumSectors)
		{
			TotalSectors = NumSectors;
		}

		if (TotalSectors == 0x500 || TotalSectors == 0x280) // Just so 1024 sector mixed mode ADFS/NET discs can be recognised as dbl sided
		{
			DiscStep[Drive] = 256 * 16;
			DiscStrt[Drive] = 0;
			DefStart[Drive] = 0;
		}
#endif
	}

	DiscInfo[Drive].Type = Type;
	MaxSects[Drive] = GetMaxSectors(Type);

}

Disc1770Result Load1770DiscImage(const char *FileName, int Drive, DiscType Type, bool readOnly)
{
	Disc1770Result Result = Disc1770Result::OpenedReadWrite;
	FILE* replacement = readOnly ? nullptr : fopen(FileName, "rb+");
	if (!replacement)
	{
		replacement = fopen(FileName, "rb");
		Result = Disc1770Result::OpenedReadOnly;
	}
	if (!replacement) return Disc1770Result::Failed;
#ifndef _WIN32
	const int ADFSSectors = Type == DiscType::ADFS ? ADFSImageSectors(replacement) : 0;
	if ((Type == DiscType::ADFS && !ADFSSectors) ||
	    (Type == DiscType::IMG && !IsMaster512DiscImage(replacement))) {
		fclose(replacement);
		return Disc1770Result::Failed;
	}
#endif

#ifdef _WIN32
	const int ADFSSectors = 0;
#endif
	Attach1770Disc(replacement, FileName, Drive, Type, Result == Disc1770Result::OpenedReadWrite, ADFSSectors);
	return Result;
}


// This function writes the control register at &FE24.

void WriteFDCControlReg(unsigned char Value) {
	// WriteLog("Disc1770: CTRL REG write of %02X\n", Value);

	ExtControl = Value;

	if (ExtControl & DRIVE_CONTROL_SELECT_DRIVE_0) {
		CurrentDisc = DiscFile[0];
		CurrentDrive = 0;
	}

	if (ExtControl & DRIVE_CONTROL_SELECT_DRIVE_1) {
		CurrentDisc = DiscFile[1];
		CurrentDrive = 1;
	}

	if ((ExtControl & DRIVE_CONTROL_SELECT_SIDE) && CurrentHead[CurrentDrive] == 0) {
		// Select side 1
		CurrentHead[CurrentDrive] = 1;
		if (CurrentDisc != nullptr) {
			fseek(CurrentDisc, TrkLen[CurrentDrive], SEEK_CUR);
		}
		DiscStrt[CurrentDrive] = DefStart[CurrentDrive];
	}

	if (!(ExtControl & DRIVE_CONTROL_SELECT_SIDE) && CurrentHead[CurrentDrive] == 1) {
		// Select side 0
		CurrentHead[CurrentDrive] = 0;
		if (CurrentDisc != nullptr) {
			fseek(CurrentDisc, 0 - TrkLen[CurrentDrive], SEEK_CUR);
		}
		DiscStrt[CurrentDrive] = 0;
	}

	// Density Select: 0 = Double, 1 = Single
	SelectedDensity = (Value & DRIVE_CONTROL_SELECT_DENSITY) != 0;
	// SelectedDensity = 1;
}

unsigned char ReadFDCControlReg() {
	return ExtControl;
}

void Reset1770() {
	CurrentDisc = DiscFile[0];
	CurrentDrive = 0;
	CurrentHead[0] = 0;
	CurrentHead[1] = 0;
	DiscStrt[0] = 0;
	DiscStrt[1] = 0;
	if (DiscFile[0]) fseek(DiscFile[0], 0, SEEK_SET);
	if (DiscFile[1]) fseek(DiscFile[1], 0, SEEK_SET);
	SetMotor(0, false);
	SetMotor(1, false);
	Status = 0;
	FDCommand = NextFDCommand = 0;
	LoadingCycles = 0;
	NMIStatus &= ~NMI_FLOPPY;
	ExtControl = DRIVE_CONTROL_SELECT_DRIVE_0; // Drive 0 selected, single density, side 0
	MaxSects[0] = GetMaxSectors(DiscInfo[0].Type);
	MaxSects[1] = GetMaxSectors(DiscInfo[1].Type);
}

bool CanChange1770Media()
{
	return (Status & WD1770_STATUS_BUSY) == 0;
}

#ifndef _WIN32
static bool IsSameFile(FILE* Image, const struct stat& Other)
{
	struct stat Mounted;
	return fstat(fileno(Image), &Mounted) == 0 &&
	       Mounted.st_dev == Other.st_dev && Mounted.st_ino == Other.st_ino;
}

bool Check1770DiscBackingFile(int Drive)
{
	FILE* Image = DiscFile[Drive];
	struct stat BackingFile;
	return Image && stat(DiscInfo[Drive].FileName, &BackingFile) == 0 &&
	       IsSameFile(Image, BackingFile) &&
	       (!DWriteable[Drive] || fflush(Image) == 0);
}

Idle1770State CaptureIdle1770State()
{
	return {ExtControl, static_cast<unsigned char>(CurrentDrive), CurrentHead[0], CurrentHead[1],
	        Track, ATrack, Sector, Data, HeadDir};
}

bool RestoreIdle1770State(const Idle1770State& state, const std::array<Idle1770Disc, 2>& discs,
                          int& failedDrive)
{
	if (state.drive > 1 || state.head0 > 1 || state.head1 > 1) return false;
	struct CloseImage { void operator()(FILE* image) const { fclose(image); } };
	std::unique_ptr<FILE, CloseImage> pending[2];
	int sectors[2]{};

	for (int drive = 0; drive < 2; ++drive)
	{
		failedDrive = drive;
		const auto& disc = discs[drive];
		if (disc.path.empty()) continue;
		if (disc.path.size() >= sizeof(DiscInfo[drive].FileName)) return false;
		// A snapshot can select a file but must never grant guest write access.
		pending[drive].reset(fopen(disc.path.c_str(), "rb"));
		struct stat info;
		if (!pending[drive] || fstat(fileno(pending[drive].get()), &info) != 0 || !S_ISREG(info.st_mode))
			return false;
		if (disc.type == DiscType::IMG && !IsMaster512DiscImage(pending[drive].get()))
			return false;
		if (disc.type == DiscType::ADFS) {
			sectors[drive] = ADFSImageSectors(pending[drive].get());
			if (!sectors[drive]) return false;
		}
	}

	for (int drive = 0; drive < 2; ++drive) {
		Close1770Disc(drive);
		DiscInfo[drive] = {};
	}
	Reset1770();
	for (int drive = 0; drive < 2; ++drive) {
		CurrentHead[drive] = drive == 0 ? state.head0 : state.head1;
		if (!pending[drive]) continue;
		const auto& disc = discs[drive];
		Attach1770Disc(pending[drive].release(), disc.path.c_str(), drive, disc.type, false, sectors[drive]);
		std::strcpy(DiscInfo[drive].FileName, disc.path.c_str());
		DiscInfo[drive].Loaded = true;
	}
	ExtControl = state.control;
	CurrentDrive = state.drive;
	CurrentDisc = DiscFile[CurrentDrive];
	SelectedDensity = (ExtControl & DRIVE_CONTROL_SELECT_DENSITY) != 0;
	Track = state.track;
	ATrack = state.actualTrack;
	Sector = state.sector;
	Data = state.data;
	HeadDir = state.stepIn;
	return true;
}

#endif

bool Set1770DiscWritable(int Drive, bool Writable)
{
	FILE* Image = DiscFile[Drive];
	if (!Image || !CanChange1770Media()) return false;
	if (DWriteable[Drive] == Writable) return true;
	if (DWriteable[Drive] && fflush(Image) != 0) return false;
	const long Position = ftell(Image);
	if (Position < 0) return false;

	FILE* Replacement = fopen(DiscInfo[Drive].FileName, Writable ? "rb+" : "rb");
	if (!Replacement) return false;
#ifndef _WIN32
	// Keep the mounted image if its pathname was replaced while the drive was open.
	struct stat Reopened;
	if (fstat(fileno(Replacement), &Reopened) != 0 || !IsSameFile(Image, Reopened)) {
		fclose(Replacement);
		return false;
	}
#endif
	if (fseek(Replacement, Position, SEEK_SET) != 0) {
		fclose(Replacement);
		return false;
	}
	if (CurrentDisc == Image) CurrentDisc = Replacement;
	DiscFile[Drive] = Replacement;
	DWriteable[Drive] = Writable;
	fclose(Image);
	return true;
}

void Close1770Disc(int Drive)
{
	if (DiscFile[Drive] != nullptr)
	{
		if (CurrentDisc == DiscFile[Drive]) CurrentDisc = nullptr;
		fclose(DiscFile[Drive]);
		DiscFile[Drive] = nullptr;
	}
	DWriteable[Drive] = false;
}

bool BuildBlankADFSImage(int Tracks, BlankADFSImage& Image)
{
	if (Tracks != 40 && Tracks != 80 && Tracks != 160) return false;

	const int Sectors = Tracks * 16;
	const int FreeSectors = Sectors - 7;
	Image.fill(0);

	// Old free-space map. The first seven sectors hold the map and root directory.
	Image[0x000] = 7;
	Image[0x0fc] = Sectors & 0xff;
	Image[0x0fd] = Sectors >> 8;
	Image[0x0ff] = (7 + Image[0x0fc] + Image[0x0fd]) & 0xff;
	Image[0x100] = FreeSectors & 0xff;
	Image[0x101] = FreeSectors >> 8;
	Image[0x1fe] = 3;
	Image[0x1ff] = (Image[0x100] + Image[0x101] + Image[0x1fe]) & 0xff;

	// Empty old-format root directory. Preserve the entry and tail layout of BeebEm images.
	constexpr int Root = 0x200;
	constexpr int Tail = Root + 5 + 47 * 26;
	Image[Root] = 1;
	std::memcpy(Image.data() + Root + 1, "Hugo", 4);
	for (int Entry = 0; Entry < 47; ++Entry)
		Image[Root + 5 + Entry * 26 + 25] = Entry;
	Image[Tail + 1] = '$';
	Image[Tail + 2] = 13;
	Image[Tail + 14] = '$';
	Image[Tail + 15] = 13;
	Image[Image.size() - 6] = 1;
	std::memcpy(Image.data() + Image.size() - 5, "Hugo", 4);
	return true;
}

bool CreateADFSImage(const char *FileName, int Tracks)
{
	BlankADFSImage Image;
	if (!BuildBlankADFSImage(Tracks, Image)) return false;
	FILE* File = fopen(FileName, "wb");
	if (!File) return false;
	const bool Written = fwrite(Image.data(), 1, Image.size(), File) == Image.size();
	return fclose(File) == 0 && Written;
}

#ifdef _WIN32
void Save1770UEF(FILE *SUEF)
{
	UEFWrite8(static_cast<int>(DiscInfo[0].Type), SUEF);
	UEFWrite8(static_cast<int>(DiscInfo[1].Type), SUEF);

	if (DiscFile[0] != nullptr)
	{
		UEFWriteString(DiscInfo[0].FileName, SUEF);
	}
	else
	{
		// No disc in drive 0
		UEFWriteString("", SUEF);
	}

	if (DiscFile[1] != nullptr)
	{
		UEFWriteString(DiscInfo[1].FileName, SUEF);
	}
	else
	{
		// No disc in drive 1
		UEFWriteString("", SUEF);
	}

	UEFWrite8(Status, SUEF);
	UEFWrite8(Data, SUEF);
	UEFWrite8(Track, SUEF);
	UEFWrite8(ATrack, SUEF);
	UEFWrite8(Sector, SUEF);
	UEFWrite8(HeadDir, SUEF);
	UEFWrite8(FDCommand, SUEF);
	UEFWrite8(NextFDCommand, SUEF);
	UEFWrite32(LoadingCycles, SUEF);
	UEFWrite32(SpinDown[0], SUEF);
	UEFWrite32(SpinDown[1], SUEF);
	UEFWrite8(UpdateTrack, SUEF);
	UEFWrite8(MultiSect, SUEF);
	UEFWrite8(StepRate, SUEF);
	UEFWrite8(SpinUp, SUEF);
	UEFWrite8(Verify, SUEF);
	UEFWrite8(LightsOn[0], SUEF);
	UEFWrite8(LightsOn[1], SUEF);
	UEFWrite32(ByteCount, SUEF);
	UEFWrite32(0, SUEF); // Was DataPos
	UEFWrite8(ExtControl, SUEF);
	UEFWrite8(CurrentDrive, SUEF);
	UEFWrite32(HeadPos[0], SUEF);
	UEFWrite32(HeadPos[1], SUEF);
	UEFWrite8(CurrentHead[0], SUEF);
	UEFWrite8(CurrentHead[1], SUEF);
	UEFWrite32(DiscStep[0], SUEF);
	UEFWrite32(DiscStep[1], SUEF);
	UEFWrite32(DiscStrt[0], SUEF);
	UEFWrite32(DiscStrt[1], SUEF);
	UEFWrite8(MaxSects[0], SUEF);
	UEFWrite8(MaxSects[1], SUEF);
	UEFWrite32(DefStart[0], SUEF);
	UEFWrite32(DefStart[1], SUEF);
	UEFWrite32(TrkLen[0], SUEF);
	UEFWrite32(TrkLen[1], SUEF);
	UEFWrite8(DWriteable[0], SUEF);
	UEFWrite8(DWriteable[1], SUEF);
	UEFWrite8(DiskDensity[0], SUEF);
	UEFWrite8(DiskDensity[1], SUEF);
	UEFWrite8(SelectedDensity, SUEF);
	UEFWrite8(RotSect, SUEF);
	UEFWriteString(FDCDLL, SUEF);
}

void Load1770UEF(FILE *SUEF, int Version)
{
	bool Loaded = false;
	bool LoadFailed = false;

	// Close current images, don't want them corrupted if
	// saved state was in middle of writing to disc.
	Close1770Disc(0);
	Close1770Disc(1);

	DiscInfo[0].Loaded = false;
	DiscInfo[1].Loaded = false;

	DiscInfo[0].Type = static_cast<DiscType>(UEFRead8(SUEF));
	DiscInfo[1].Type = static_cast<DiscType>(UEFRead8(SUEF));

	char FileName[UEFSTATE_MAX_PATH];
	ZeroMemory(FileName, sizeof(FileName));

	if (Version >= 14)
	{
		UEFReadString(FileName, sizeof(FileName), SUEF);
	}
	else
	{
		UEFReadBuf(FileName, sizeof(FileName), SUEF);
	}

	if (FileName[0] != '\0')
	{
		// Load drive 0
		Loaded = true;
		mainWin->Load1770DiscImage(FileName, 0, DiscInfo[0].Type);
		if (DiscFile[0] == nullptr)
			LoadFailed = true;
	}

	ZeroMemory(FileName, sizeof(FileName));

	if (Version >= 14)
	{
		UEFReadString(FileName, sizeof(FileName), SUEF);
	}
	else
	{
		UEFReadBuf(FileName, sizeof(FileName), SUEF);
	}

	if (FileName[0] != '\0')
	{
		// Load drive 1
		Loaded = true;
		mainWin->Load1770DiscImage(FileName, 1, DiscInfo[1].Type);
		if (DiscFile[1] == nullptr)
			LoadFailed = true;
	}

	if (Loaded && !LoadFailed)
	{
		Status = UEFRead8(SUEF);
		Data = UEFRead8(SUEF);
		Track = UEFRead8(SUEF);
		ATrack = UEFRead8(SUEF);
		Sector = UEFRead8(SUEF);
		HeadDir = UEFReadBool(SUEF);
		FDCommand = UEFRead8(SUEF);
		NextFDCommand = UEFRead8(SUEF);
		LoadingCycles = UEFRead32(SUEF);
		SpinDown[0] = UEFRead32(SUEF);
		SpinDown[1] = UEFRead32(SUEF);
		UpdateTrack = UEFReadBool(SUEF);
		MultiSect = UEFReadBool(SUEF);
		StepRate = UEFRead8(SUEF);
		SpinUp = UEFReadBool(SUEF);
		Verify = UEFReadBool(SUEF);
		LightsOn[0] = UEFReadBool(SUEF);
		LightsOn[1] = UEFReadBool(SUEF);
		ByteCount = UEFRead32(SUEF);
		/* long DataPos = */UEFRead32(SUEF);
		ExtControl = UEFRead8(SUEF);
		CurrentDrive = UEFRead8(SUEF);
		HeadPos[0] = UEFRead32(SUEF);
		HeadPos[1] = UEFRead32(SUEF);
		CurrentHead[0] = UEFRead8(SUEF);
		CurrentHead[1] = UEFRead8(SUEF);
		DiscStep[0] = UEFRead32(SUEF);
		DiscStep[1] = UEFRead32(SUEF);
		DiscStrt[0] = UEFRead32(SUEF);
		DiscStrt[1] = UEFRead32(SUEF);
		MaxSects[0] = UEFRead8(SUEF);
		MaxSects[1] = UEFRead8(SUEF);
		DefStart[0] = UEFRead32(SUEF);
		DefStart[1] = UEFRead32(SUEF);
		TrkLen[0] = UEFRead32(SUEF);
		TrkLen[1] = UEFRead32(SUEF);
		DWriteable[0] = UEFReadBool(SUEF);
		DWriteable[1] = UEFReadBool(SUEF);
		DiskDensity[0] = UEFReadBool(SUEF);
		if (Version <= 9)
			DiskDensity[1] = DiskDensity[0];
		else
			DiskDensity[1] = UEFReadBool(SUEF);
		SelectedDensity = UEFReadBool(SUEF);
		RotSect = UEFRead8(SUEF);

		ZeroMemory(FDCDLL, sizeof(FDCDLL));

		if (Version >= 14)
		{
			UEFReadString(FDCDLL, sizeof(FDCDLL), SUEF);
		}
		else
		{
			UEFReadBuf(FDCDLL, sizeof(FDCDLL), SUEF);
		}

		if (MachineType != Model::Master128 && MachineType != Model::MasterET)
		{
			mainWin->LoadFDC(FDCDLL, false);
		}
	}
}

#endif
