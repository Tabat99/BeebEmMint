// SPDX-License-Identifier: GPL-2.0-or-later
// Serializes and validates UEF machine states, restores supported devices and media, and
// manages quick-save history.

#include "QtState.h"
#include "QtZipMedia.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>

#include "Host.h"
#include "Machine.h"
#include "Music5000.h"
#include "JimRam.h"
#include "Sasi.h"
#include "Teletext.h"
#include "Disc1770.h"
#include "DiscInfo.h"
#include "Rtc.h"
#include "PALRom.h"
#include "6502core.h"
#include "AtoDConv.h"
#include "BeebMem.h"
#include "Disc8271.h"
#include "Econet.h"
#include "Sound.h"
#include "Serial.h"
#include "SysVia.h"
#include "UefState.h"
#include "Tube.h"
#include "Arm.h"
#include "ArmTube.h"
#include "SprowCoPro.h"
#include "Master512CoPro.h"
#include "Z80mem.h"
#include "Z80.h"
#include "Uef.h"
#include "UserVia.h"
#include "Version.h"

namespace {
constexpr char signature[] = "UEF File!";
constexpr int version = 16;
constexpr qint64 maxStateSize = 72 * 1024 * 1024;
constexpr int romSize = sizeof(Roms[0]);
constexpr int viaSize = 26;
constexpr unsigned idleDiscDataSize = 118;
constexpr unsigned discBusy = 0x80;
enum ChunkId {
    Cpu = 0x0460, MemoryControl = 0x0461, Memory = 0x0462, Shadow = 0x0463,
    Private = 0x0464, FilingRam = 0x0465, SidewaysRam = 0x0466,
    Via = 0x0467, Video = 0x0468, Machine = 0x046a, Sound = 0x046b,
    Identification = 0x046c, Floppy = 0x046e, Tube = 0x0470, ParasiteCpu = 0x0471,
    ParasiteRam = 0x0472, Adc = 0x0474, SidewaysRom = 0x0475, Music5000 = 0x0477, Z80Cpu = 0x0478, Master512Cpu = 0x047b, PalRom = 0x047c,
    StoppedUefTape = 0x04f0, // BeebEmMint extension chunks.
    IdleWd1770 = 0x04f1, MasterCmos = 0x04f2, Z80Runtime = 0x04f3, Master512Boot = 0x04f4, AcornArmState = 0x04f5, SprowArmState = 0x04f6, JimRamState = 0x04f7, ExtendedJimRamState = 0x04f8,
};
// Close the C file stream owned by the snapshot reader.
struct CloseFile { void operator()(FILE* file) const { fclose(file); } };
using File = std::unique_ptr<FILE, CloseFile>;

struct Chunk { unsigned id; QByteArray payload; };
struct Snapshot {
    std::vector<Chunk> chunks;
    Model model = Model::B;
    ModelBFdc modelBFdc = ModelBFdc::Native8271;
    bool wd = false;
    bool music5000 = false;
    QByteArray jimRam;
    JimRam::Card jimCard = JimRam::Card::None;
    Idle1770State wd1770{};
    std::array<Idle1770Disc, 2> wdDiscs;
    QByteArray cmos;
    int bootFilingSystem = -1;
    TubeDevice tube = TubeDevice::None;
    int hostCycles = -1;
    std::array<std::string, 2> discPaths;
    std::unique_ptr<UEFTapeImage> tape;
    std::vector<TapeMapEntry> tapeMap;
    QByteArray tapePath;
    int tapeSpeed = 0;
    int tapePosition = 0;
    bool tapeUnlock = false;
};

// Read an unsigned byte from a validated state payload.
uint8_t Byte(const QByteArray& data, qsizetype offset)
{
    return static_cast<uint8_t>(data[offset]);
}

// Read a little-endian 32-bit value from a state payload.
uint32_t Word(const QByteArray& data, qsizetype offset)
{
    return qFromLittleEndian<uint32_t>(data.constData() + offset);
}

// Format the error shown when a snapshot cannot be read.
QString CannotRead(const QString& path)
{
    return QObject::tr("Could not read state file:\n%1").arg(path);
}

// Load a snapshot file into a byte buffer after checking its size.
QString ReadFile(const QString& path, QByteArray& bytes)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) || file.size() > maxStateSize)
        return CannotRead(path);
    bytes = file.read(maxStateSize + 1);
    if (file.error() != QFile::NoError || bytes.size() > maxStateSize)
        return CannotRead(path);
    return {};
}

// Commit snapshot bytes through an atomic save file.
QString WriteFile(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return QObject::tr("Could not write state file:\n%1").arg(path);
    return {};
}

// Wrap a core serializer in a UEF chunk with its own recorded payload length.
void WriteChunk(FILE* output, unsigned id, void (*write)(FILE*))
{
    UEFWrite16(id, output);
    UEFWrite32(0, output);
    const long start = ftell(output);
    write(output);
    const long end = ftell(output);
    if (start < 4 || end < start || fseek(output, start - 4, SEEK_SET))
        throw UEFStateResult::WriteFailed;
    UEFWrite32(static_cast<unsigned>(end - start), output);
    if (fseek(output, end, SEEK_SET)) throw UEFStateResult::WriteFailed;
}

// Check whether snapshot handling supports this BBC model.
bool SupportsStateModel(Model model)
{
    return model == Model::B || UsesWd1770(model);
}

// Identify the Z80 second processors that use Z80 snapshot chunks.
bool IsZ80Tube(TubeDevice tube)
{
    return tube == TubeDevice::AcornZ80 || tube == TubeDevice::TorchZ80;
}

// Check whether snapshots support this model and second-processor combination.
bool SupportsStateTube(Model model, TubeDevice tube)
{
    switch (tube) {
    case TubeDevice::None:
    case TubeDevice::Acorn65C02:
    case TubeDevice::AcornZ80:
    case TubeDevice::TorchZ80:
    case TubeDevice::AcornArm:
    case TubeDevice::SprowArm:
        return true;
    case TubeDevice::Master512CoPro:
        return model == Model::Master128;
    default:
        return false;
    }
}

// Write the idle WD1770 controller and mounted image details.
void SaveIdleWd1770(FILE* file)
{
    const auto state = CaptureIdle1770State();
    for (const unsigned value : {1u, unsigned(state.control), unsigned(state.drive), unsigned(state.head0),
         unsigned(state.head1), unsigned(state.track), unsigned(state.actualTrack),
         unsigned(state.sector), unsigned(state.data), unsigned(state.stepIn)})
        UEFWrite8(value, file);

    for (int drive = 0; drive < 2; ++drive) {
        const auto& disc = DiscInfo[drive];
        UEFWrite8(static_cast<unsigned>(disc.Loaded ? disc.Type : DiscType::SSD), file);
        UEFWrite8(0, file); // Keep the legacy write-access field in the file format.
        UEFWriteString(disc.Loaded ? disc.FileName : "", file);
    }
}

constexpr int jimPageRecord = 4 + JimRam::PageSize;

// Save device state and paths to persistent media. ZIP mounts have temporary paths.

QString Serialize(QByteArray& bytes)
{
    if (JimRam::Pages.size() > static_cast<std::size_t>(maxStateSize / jimPageRecord))
        return QObject::tr("The populated JIM RAM exceeds the save-state size limit.");
    const auto zipMessage = QObject::tr("Eject ZIP-backed media or mount an extracted image before saving a state.");
    for (int drive = 0; drive < 2; ++drive) {
        if (DiscInfo[drive].Loaded && IsZipMediaPath(QFile::decodeName(DiscInfo[drive].FileName)))
            return zipMessage;
    }
    if (SerialGetTapeState() != SerialTapeState::NoTape && IsZipMediaPath(QFile::decodeName(TapeFileName)))
        return zipMessage;
    if (EconetEnabled) return QObject::tr("Turn off Econet before saving a state.");
    if (!SupportsStateModel(MachineType))
        return QObject::tr("Save states support BBC Model B, Model B Plus and Master 128.");
    if (!SupportsStateTube(MachineType, TubeType))
        return QObject::tr("Save states are unavailable for the selected second processor.");
    const auto transport = SerialGetTapeState();
    if (transport != SerialTapeState::NoTape) {
        if (!SerialTapeIsUef()) return QObject::tr("Eject the CSW cassette before saving a state.");
        if (transport != SerialTapeState::Stopped)
            return QObject::tr("Stop the UEF cassette before saving a state.");
        if (SerialTapeIsModified() || !TapeFileName[0] || !QFileInfo(QFile::decodeName(TapeFileName)).isFile())
            return QObject::tr("Save the UEF cassette to an image file before saving a state.");
    }
    if (!CanChangeFloppyMedia())
        return QObject::tr("The floppy controller is busy. Try saving after disc activity finishes.");
    if (!NativeFDC) {
        for (int drive = 0; drive < 2; ++drive) {
            if (DiscInfo[drive].Loaded && !Check1770DiscBackingFile(drive))
                return QObject::tr("Could not verify the disc image in drive %1.").arg(drive);
        }
    }

    char* data = nullptr;
    size_t size = 0;
    File output(open_memstream(&data, &size));
    if (!output) return QObject::tr("Could not allocate a state buffer.");
    try {
        auto* file = output.get();
        UEFWriteBuf(signature, sizeof(signature), file);
        UEFWrite16(version, file);
        WriteChunk(file, Identification, [](FILE* f) {
            char id[16] = "BeebEm";
            id[14] = VERSION_MAJOR;
            id[15] = VERSION_MINOR;
            UEFWriteBuf(id, sizeof(id), f);
        });
        WriteChunk(file, Machine, [](FILE* f) {
            UEFWrite8(static_cast<unsigned>(MachineType), f);
            // 0 and 1 retain their original meanings; 2–4 identify Model B expansion boards.
            const auto controller = MachineType == Model::B && !NativeFDC
                ? 1 + static_cast<unsigned>(ModelBFloppyController) : static_cast<unsigned>(!NativeFDC);
            UEFWrite8(controller, f);
            UEFWrite8(static_cast<unsigned>(TubeType), f);
            UEFWrite16(2, f); // Logical keyboard map, from the original enum.
            char reserved[257]{};
            UEFWriteBuf(reserved, sizeof(reserved), f);
        });
        WriteChunk(file, Cpu, Save6502UEF);
        SaveMemUEF(file);
        WriteChunk(file, Video, SaveVideoUEF);
        WriteChunk(file, Via, SaveSysVIAUEF);
        WriteChunk(file, Via, SaveUserVIAUEF);
        WriteChunk(file, Sound, SaveSoundUEF);
        if (Music5000Enabled) WriteChunk(file, Music5000, SaveMusic5000UEF);
        if (JimRam::Active == JimRam::Card::Ram64K) {
            WriteChunk(file, JimRamState, [](FILE* f) {
                UEFWrite8(JimRam::Page, f);
                const JimRam::PageData zero{};
                for (unsigned index = 0; index < 256; ++index) {
                    const auto page = JimRam::Pages.find(index);
                    const auto& data = page == JimRam::Pages.end() ? zero : page->second;
                    UEFWriteBuf(data.data(), data.size(), f);
                }
            });
        } else if (JimRam::Active != JimRam::Card::None) {
            WriteChunk(file, ExtendedJimRamState, [](FILE* f) {
                UEFWrite8(JimRam::RegisterCount(JimRam::Active), f);
                UEFWrite32(JimRam::Page, f);
                for (const auto& [index, page] : JimRam::Pages) {
                    UEFWrite32(index, f);
                    UEFWriteBuf(page.data(), page.size(), f);
                }
            });
        }
        if (NativeFDC) WriteChunk(file, Floppy, Save8271UEF);
        else WriteChunk(file, IdleWd1770, SaveIdleWd1770);
        if (MachineType == Model::Master128) {
            WriteChunk(file, MasterCmos, [](FILE* f) {
                UEFWriteBuf(RTCGetCMOSData(Model::Master128), 50, f);
            });
        }
        WriteChunk(file, Adc, SaveAtoDUEF);
        if (TubeType != TubeDevice::None) WriteChunk(file, Tube, SaveTubeUEF);
        if (TubeType == TubeDevice::Acorn65C02) {
            WriteChunk(file, ParasiteCpu, Save65C02UEF);
            WriteChunk(file, ParasiteRam, Save65C02MemUEF);
        } else if (IsZ80Tube(TubeType)) {
            WriteChunk(file, Z80Cpu, SaveZ80UEF);
            WriteChunk(file, Z80Runtime, SaveZ80RuntimeUEF);
        } else if (TubeType == TubeDevice::AcornArm) {
            WriteChunk(file, AcornArmState, SaveAcornArmState);
        } else if (TubeType == TubeDevice::SprowArm) {
            WriteChunk(file, SprowArmState, SaveSprowArmState);
        } else if (TubeType == TubeDevice::Master512CoPro) {
            WriteChunk(file, Master512Cpu, [](FILE* f) { master512CoPro.SaveState(f); });
            if (RTCGetBootFilingSystem() >= 0)
                WriteChunk(file, Master512Boot, [](FILE* f) { UEFWrite8(RTCGetBootFilingSystem(), f); });
        }
        if (transport == SerialTapeState::Stopped) {
            WriteChunk(file, StoppedUefTape, [](FILE* f) {
                UEFWrite8(1, f);
                UEFWrite32(TapeState.ClockSpeed, f);
                UEFWrite32(SerialGetTapeClock(), f);
                UEFWrite8(TapeState.Unlock, f);
                UEFWriteBuf(TapeFileName, std::strlen(TapeFileName), f);
            });
        }
        if (fclose(output.release())) throw UEFStateResult::WriteFailed;
        std::unique_ptr<char, decltype(&std::free)> buffer(data, std::free);
        if (size > static_cast<std::size_t>(maxStateSize))
            return QObject::tr("The machine state exceeds the save-state size limit.");
        bytes = QByteArray(buffer.get(), static_cast<qsizetype>(size));
        return {};
    } catch (UEFStateResult) {
        output.reset();
        std::free(data);
        return QObject::tr("Could not serialize the machine state.");
    }
}

// Validate saved video state before passing it to the core.
bool ValidVideo(const QByteArray& block)
{
    // The existing renderer uses the serialized scan-line counters directly.
    return block.size() == 112 && Byte(block, 1) <= 127 &&
        (Byte(block, 42) == 1 || Byte(block, 42) == 2) &&
        qFromLittleEndian<uint16_t>(block.constData() + 35) <= BEEBEM_BITMAP_WIDTH &&
        Word(block, 37) <= BEEBEM_BITMAP_WIDTH * BEEBEM_BITMAP_HEIGHT &&
        Word(block, 43) <= 0xffff && Word(block, 47) <= 0xffff &&
        Word(block, 51) <= BEEBEM_BITMAP_HEIGHT &&
        Word(block, 71) <= 256 && Word(block, 75) <= 256 && Word(block, 79) <= 16 &&
        Word(block, 86) <= 0x7ffff && Word(block, 90) <= 1016 &&
        Word(block, 108) <= 1'000'000;
}

// Resolve a snapshot's media reference and try a nearby file when needed.
QString ResolveMedia(const QString& statePath, QByteArray path)
{
    path.replace('\\', '/');
    const auto original = QFile::decodeName(path);
    const QDir directory = QFileInfo(statePath).absoluteDir();
    const auto absolute = directory.absoluteFilePath(original);
    if (IsZipMediaPath(QDir::cleanPath(absolute))) return {};
    if (QFileInfo(absolute).isFile()) return absolute;
    // A Windows absolute path can be relocated by putting the image next to the state.
    const auto sibling = directory.absoluteFilePath(QFileInfo(original).fileName());
    return QFileInfo(sibling).isFile() ? sibling : QString();
}

// Check snapshot fields and chunk lengths before handing data to the core loaders.
QString Parse(const QString& path, const QByteArray& bytes, Snapshot& snapshot)
{
    const auto invalid = QObject::tr("This is not a complete, valid BeebEm state file.");
    const auto unsupported = QObject::tr("This state uses hardware or a controller state that BeebEmMint cannot restore.");
    if (bytes.size() < 12 || !bytes.startsWith(QByteArray(signature, sizeof(signature))))
        return invalid;
    if (qFromLittleEndian<uint16_t>(bytes.constData() + 10) != version)
        return QObject::tr("This build supports BeebEm UEF state version 16.");

    std::array<bool, 256> seen{};
    std::array<bool, 2> vias{};
    std::array<bool, ROM_BANK_COUNT> banks{};
    for (qsizetype offset = 12; offset < bytes.size();) {
        if (bytes.size() - offset < 6) return invalid;
        const auto id = qFromLittleEndian<uint16_t>(bytes.constData() + offset);
        const auto length = Word(bytes, offset + 2);
        offset += 6;
        if (length > bytes.size() - offset || id < 0x0460 || id >= 0x0500) return invalid;
        const auto block = bytes.mid(offset, length);
        offset += length;

        const bool repeated = id == Via || id == SidewaysRam || id == SidewaysRom || id == PalRom;
        if (!repeated && seen[id - 0x0400]) return invalid;
        seen[id - 0x0400] = true;

        switch (id) {
        case Identification:
            if (length != 16 || !block.startsWith(QByteArray("BeebEm\0", 7))) return invalid;
            break;
        case Machine: {
            if (length < 5) return invalid;
            snapshot.model = static_cast<Model>(Byte(block, 0));
            snapshot.tube = static_cast<TubeDevice>(Byte(block, 2));
            const auto controller = Byte(block, 1);
            if (!SupportsStateModel(snapshot.model) || !SupportsStateTube(snapshot.model, snapshot.tube))
                return unsupported;
            if (snapshot.model == Model::B) {
                if (controller == 1 || controller > 4) return unsupported;
                if (controller) snapshot.modelBFdc = static_cast<ModelBFdc>(controller - 1);
            } else if (controller != 1) {
                return unsupported;
            }
            snapshot.wd = controller != 0;
            break;
        }
        case Cpu:
            if (length != 16) return invalid;
            if (Word(block, 7) <= CycleCountWrap)
                snapshot.hostCycles = static_cast<int>(Word(block, 7));
            break;
        case Tube:
            // Validate FIFO counts before handing the block to the device.
            if (length != 45 || Byte(block, 0) > 0x3f || Byte(block, 25) > TubeBufferLength ||
                Byte(block, 35) > 2 || Byte(block, 39) > 2)
                return invalid;
            break;
        case ParasiteCpu:
            if (length != 16 || (Byte(block, 11) & ~(TUBE_IRQ_R1 | TUBE_IRQ_R4)) ||
                (Byte(block, 12) & ~TUBE_NMI_R3) || Byte(block, 13) > 1)
                return invalid;
            if ((Byte(block, 15) & 0x80) &&
                ((Byte(block, 15) & ~(0x80 | TUBE_NMI_R3)) ||
                 (Byte(block, 14) != 0 && Byte(block, 14) != 7)))
                return invalid;
            break;
        case ParasiteRam:
            if (length != 65536) return invalid;
            break;
        case Z80Cpu: {
            constexpr qsizetype registers = 65536;
            if (length != registers + 37 || Byte(block, registers + 4) > 1 ||
                Byte(block, registers + 17) > 1 || Byte(block, registers + 36) > 1 ||
                qFromLittleEndian<uint16_t>(block.constData() + registers + 28) > 1 ||
                qFromLittleEndian<uint16_t>(block.constData() + registers + 30) > 1)
                return invalid;
            break;
        }
        case SprowArmState:
            if (!CSprowCoPro::ValidateMintState(block.constData(), block.size())) return invalid;
            break;
        case AcornArmState:
            if (!CArm::ValidateMintState(block.constData(), block.size())) return invalid;
            break;
        case Master512Cpu:
            if (!ValidateMaster512State(block.constData(), block.size())) return invalid;
            break;
        case Master512Boot:
            if (length != 1 || Byte(block, 0) >= ROM_BANK_COUNT) return invalid;
            snapshot.bootFilingSystem = Byte(block, 0);
            break;
        case Z80Runtime:
            if (length != 2 || Byte(block, 0) != 1 || Byte(block, 1) > 0x0f)
                return invalid;
            break;
        case MemoryControl:
            if (length != 2) return invalid;
            break;
        case Memory:
            if (length != 32768) return invalid;
            break;
        case Shadow:
            if (length != 32768 && length != 32770) return invalid;
            break;
        case Private:
            if (length != 4096 && length != 12288) return invalid;
            break;
        case FilingRam:
            if (length != 8192) return invalid;
            break;
        case MasterCmos:
            if (length != 50) return invalid;
            snapshot.cmos = block;
            continue;
        case SidewaysRam:
        case SidewaysRom:
        case PalRom: {
            if (length < 2) return invalid;
            const auto bank = Byte(block, 0);
            if (bank >= banks.size() || banks[bank]) return invalid;
            banks[bank] = true;
            if (id == SidewaysRam) {
                if (length != romSize + 1) return invalid;
            } else if (id == PalRom) {
                if (length != MAX_PALROM_SIZE + 4 || Byte(block, 1) != static_cast<unsigned>(BankType::Rom) ||
                    Byte(block, 2) == 0 || Byte(block, 2) > static_cast<unsigned>(PALRomType::wwplusii) ||
                    Byte(block, 3) > 7)
                    return invalid;
            } else if (!((Byte(block, 1) == static_cast<unsigned>(BankType::Empty) && length == 2) ||
                         (Byte(block, 1) == static_cast<unsigned>(BankType::Rom) && length == romSize + 2)))
                return invalid;
            break;
        }
        case Via: {
            // Windows 4.23 writes a 26-byte System VIA without the shift trigger.
            if (length != viaSize && length != viaSize + 4) return invalid;
            const auto type = Byte(block, 0);
            if (type > 1 || vias[type] || (type == 1 && length != viaSize + 4)) return invalid;
            if (length == viaSize + 4) {
                const auto trigger = static_cast<int32_t>(Word(block, viaSize));
                if (trigger != CycleCountTMax && (trigger < -CycleCountWrap || trigger > CycleCountWrap))
                    return invalid;
            }
            vias[type] = true;
            break;
        }
        case Video:
            if (!ValidVideo(block)) return invalid;
            break;
        case Sound:
            if (length != 20 || Byte(block, 6) > 15 || Byte(block, 7) > 15 ||
                Byte(block, 8) > 15 || Byte(block, 10) > 15 || Byte(block, 11) > 3)
                return invalid;
            break;
        case JimRamState:
            if (length != JimRam::LegacyCapacity + 1 || !snapshot.jimRam.isEmpty()) return invalid;
            snapshot.jimCard = JimRam::Card::Ram64K;
            snapshot.jimRam = block;
            continue;
        case ExtendedJimRamState: {
            if (length < 5 || (length - 5) % jimPageRecord || !snapshot.jimRam.isEmpty())
                return invalid;
            const int registers = Byte(block, 0);
            if (registers != 2 && registers != 3) return invalid;
            const unsigned limit = 1u << (8 * registers);
            if (Word(block, 1) >= limit) return invalid;
            unsigned previous = 0;
            for (qsizetype pos = 5; pos < block.size(); pos += jimPageRecord) {
                const auto index = Word(block, pos);
                if (index >= limit || (pos != 5 && index <= previous)) return invalid;
                previous = index;
            }
            snapshot.jimCard = static_cast<JimRam::Card>(registers);
            snapshot.jimRam = block;
            continue;
        }
        case Music5000: {
            constexpr int registerOffset = 2048 + 16 * 4;
            if (length != registerOffset + 13 || Byte(block, registerOffset) >= 16 ||
                Byte(block, registerOffset + 1) >= 8 || Byte(block, registerOffset + 2) > 1)
                return invalid;
            for (int offset : {registerOffset + 4, registerOffset + 8}) {
                const auto sample = static_cast<int32_t>(Word(block, offset));
                if (sample < -131072 || sample > 131072) return invalid;
            }
            snapshot.music5000 = true;
            break;
        }
        case IdleWd1770: {
            if (length < 22 || Byte(block, 0) != 1 || Byte(block, 2) > 1 ||
                Byte(block, 3) > 1 || Byte(block, 4) > 1 || Byte(block, 9) > 1)
                return invalid;
            snapshot.wd1770 = {Byte(block, 1), Byte(block, 2), Byte(block, 3), Byte(block, 4),
                               Byte(block, 5), Byte(block, 6), Byte(block, 7), Byte(block, 8), Byte(block, 9) != 0};
            qsizetype pos = 10;
            for (auto& disc : snapshot.wdDiscs) {
                if (block.size() - pos < 6 || Byte(block, pos) > static_cast<unsigned>(DiscType::IMG) ||
                    Byte(block, pos + 1) > 1)
                    return invalid;
                disc.type = static_cast<DiscType>(Byte(block, pos));
                const bool legacyWritable = Byte(block, pos + 1) != 0;
                const auto size = Word(block, pos + 2);
                pos += 6;
                if (size >= MAX_PATH || size > block.size() - pos || (!size && legacyWritable)) return invalid;
                if (size) {
                    const auto name = block.mid(pos, size);
                    if (name.contains('\0')) return invalid;
                    const auto resolved = ResolveMedia(path, name);
                    if (resolved.isEmpty())
                        return QObject::tr("State references a missing disc image:\n%1").arg(QFile::decodeName(name));
                    disc.path = QFile::encodeName(resolved).toStdString();
                }
                pos += size;
            }
            if (pos != block.size()) return invalid;
            continue;
        }
        case Floppy: {
            qsizetype pos = 0;
            for (auto& disc : snapshot.discPaths) {
                if (block.size() - pos < 4) return invalid;
                const auto size = Word(block, pos);
                pos += 4;
                if (size >= MAX_PATH || size > block.size() - pos) return invalid;
                if (size) {
                    const auto name = block.mid(pos, size);
                    if (name.contains('\0')) return invalid;
                    const auto resolved = ResolveMedia(path, name);
                    if (resolved.isEmpty())
                        return QObject::tr("State references a missing disc image:\n%1").arg(QFile::decodeName(name));
                    disc = QFile::encodeName(resolved).toStdString();
                }
                pos += size;
            }
            if (block.size() - pos != idleDiscDataSize) return invalid;
            if (Byte(block, pos + 5) & discBusy)
                return QObject::tr("This state was saved during a floppy command. Use an idle-drive state.");
            break;
        }
        case Adc:
            if (length != 8) return invalid;
            {
                const auto trigger = static_cast<int32_t>(Word(block, 4));
                if (trigger != CycleCountTMax && (trigger < -CycleCountWrap || trigger > 1'000'000))
                    return invalid;
            }
            break;
        case StoppedUefTape: {
            if (length <= 10 || length >= 10 + MAX_PATH || Byte(block, 0) != 1 || Byte(block, 9) > 1)
                return invalid;
            const auto speed = Word(block, 1);
            const auto position = Word(block, 5);
            if (std::find(std::begin(TapeClockSpeeds), std::end(TapeClockSpeeds), speed) ==
                std::end(TapeClockSpeeds) || position > speed * 3600)
                return invalid;
            const auto original = block.mid(10);
            if (original.contains('\0')) return invalid;
            const auto image = ResolveMedia(path, original);
            if (image.isEmpty())
                return QObject::tr("Could not find the state's UEF cassette:\n%1").arg(QFile::decodeName(original));
            snapshot.tapePath = QFile::encodeName(image);
            if (snapshot.tapePath.size() >= MAX_PATH) return invalid;
            snapshot.tapeSpeed = static_cast<int>(speed);
            snapshot.tapePosition = static_cast<int>(position);
            snapshot.tapeUnlock = Byte(block, 9) != 0;
            snapshot.tape = std::make_unique<UEFTapeImage>();
            snapshot.tape->SetClock(snapshot.tapeSpeed);
            snapshot.tape->SetUnlock(snapshot.tapeUnlock);
            if (snapshot.tape->Open(snapshot.tapePath.constData()) != UEFResult::Success)
                return QObject::tr("Could not load the state's UEF cassette:\n%1").arg(image);
            snapshot.tape->CreateTapeMap(snapshot.tapeMap);
            continue; // Already parsed; this is not a core payload.
        }
        default:
            return unsupported;
        }
        snapshot.chunks.push_back({id, block});
    }

    if (snapshot.music5000 && !snapshot.jimRam.isEmpty()) return invalid;
    for (auto id : {Identification, Machine, Cpu, MemoryControl, Memory, Via, Video, Sound, Adc}) {
        if (!seen[id - 0x0400]) return invalid;
    }
    const bool wd = snapshot.wd;
    const bool master = snapshot.model == Model::Master128;
    const bool extendedMemory = master || snapshot.model == Model::BPlus;
    if (seen[Floppy - 0x0400] == wd || seen[IdleWd1770 - 0x0400] != wd ||
        seen[Shadow - 0x0400] != extendedMemory || seen[Private - 0x0400] != extendedMemory ||
        seen[FilingRam - 0x0400] != master || seen[MasterCmos - 0x0400] != master)
        return invalid;
    for (const auto& chunk : snapshot.chunks) {
        if ((chunk.id == Shadow && chunk.payload.size() != (master ? 32770 : 32768)) ||
            (chunk.id == Private && chunk.payload.size() != (master ? 4096 : 12288)))
            return invalid;
    }
    const bool expects65C02 = snapshot.tube == TubeDevice::Acorn65C02;
    const bool expectsZ80 = IsZ80Tube(snapshot.tube);
    const bool expectsMaster512 = snapshot.tube == TubeDevice::Master512CoPro;
    if (seen[Tube - 0x0400] != (snapshot.tube != TubeDevice::None) ||
        seen[ParasiteCpu - 0x0400] != expects65C02 ||
        seen[ParasiteRam - 0x0400] != expects65C02 ||
        seen[Z80Cpu - 0x0400] != expectsZ80 ||
        seen[Master512Cpu - 0x0400] != expectsMaster512 ||
        seen[AcornArmState - 0x0400] != (snapshot.tube == TubeDevice::AcornArm) ||
        seen[SprowArmState - 0x0400] != (snapshot.tube == TubeDevice::SprowArm) ||
        (seen[Master512Boot - 0x0400] && !expectsMaster512) ||
        (seen[Z80Runtime - 0x0400] && !expectsZ80) ||
        (snapshot.tube == TubeDevice::TorchZ80 && !seen[Z80Runtime - 0x0400]))
        return invalid;
    if (!vias[0] || !vias[1]) return invalid;
    for (bool bank : banks) {
        if (!bank) return invalid;
    }
    return {};
}

// Restore the validated snapshot and its attached devices into the emulator.
QString Apply(Snapshot& snapshot)
{
    if (SASIHasImage() && (snapshot.music5000 || !snapshot.jimRam.isEmpty()))
        return QObject::tr("Disable Torch SASI before restoring a state that uses the JIM address window.");
    // Open every validated payload before changing the running machine.
    std::vector<File> inputs;
    inputs.reserve(snapshot.chunks.size());
    for (auto& chunk : snapshot.chunks) {
        inputs.emplace_back(fmemopen(chunk.payload.data(), chunk.payload.size(), "rb"));
        if (!inputs.back()) return QObject::tr("Could not prepare the state data.");
    }
    if (snapshot.tube == TubeDevice::Acorn65C02) {
        const auto rom = std::filesystem::path(mainWin->GetUserDataPath()) / "BeebFile" / "6502Tube.rom";
        if (!Load65C02BootRom(rom.c_str()))
            return QObject::tr("Install a readable 2,048-byte 6502Tube.rom at:\n%1")
                .arg(QFile::decodeName(rom.c_str()));
    }
    if (IsZ80Tube(snapshot.tube)) {
        const bool torch = snapshot.tube == TubeDevice::TorchZ80;
        const auto rom = std::filesystem::path(mainWin->GetUserDataPath()) / "BeebFile" /
                         (torch ? "CCPN102.rom" : "Z80.rom");
        const auto loadRom = torch ? LoadTorchZ80BootRom : LoadAcornZ80BootRom;
        if (!loadRom(rom.c_str()))
            return QObject::tr("Install a readable %1-byte boot ROM at:\n%2")
                .arg(torch ? 8192 : 4096).arg(QFile::decodeName(rom.c_str()));
    }
    if (snapshot.tube == TubeDevice::Master512CoPro) {
        const auto rom = std::filesystem::path(mainWin->GetUserDataPath()) / "BeebFile" / "BIOS.rom";
        if (!LoadMaster512BootRom(rom.c_str()))
            return QObject::tr("Install a readable 16,384-byte BIOS.rom at:\n%1")
                .arg(QFile::decodeName(rom.c_str()));
    }
    std::unique_ptr<CArm> armProcessor;
    if (snapshot.tube == TubeDevice::AcornArm) {
        const auto rom = std::filesystem::path(mainWin->GetUserDataPath()) / "BeebFile" / "ARMeval_100.rom";
        armProcessor = std::make_unique<CArm>();
        if (armProcessor->init(rom.c_str()) != CArm::InitResult::Success)
            return QObject::tr("Install a readable 16,384-byte ARMeval_100.rom at:\n%1")
                .arg(QFile::decodeName(rom.c_str()));
        for (std::size_t i = 0; i < snapshot.chunks.size(); ++i) {
            if (snapshot.chunks[i].id == AcornArmState)
                armProcessor->LoadMintState(inputs[i].get());
        }
    }
    std::unique_ptr<CSprowCoPro> sprowProcessor;
    if (snapshot.tube == TubeDevice::SprowArm) {
        const auto rom = std::filesystem::path(mainWin->GetUserDataPath()) / "BeebFile" / "Sprow.rom";
        sprowProcessor = std::make_unique<CSprowCoPro>();
        if (sprowProcessor->Init(rom.c_str(), false) != CSprowCoPro::InitResult::Success)
            return QObject::tr("Could not initialize Sprow ARM with the 524,288-byte boot ROM at:\n%1")
                .arg(QFile::decodeName(rom.c_str()));
    }
    QByteArray osRom;
    if (snapshot.model != MachineType) {
        auto name = QFile::decodeName(RomConfig.GetFileName(snapshot.model, 0).c_str());
        if (QDir::isRelativePath(name)) name.replace(QLatin1Char('\\'), QLatin1Char('/'));
        const QDir romFolder(QFile::decodeName(mainWin->GetUserDataPath()) + "/BeebFile");
        QFile rom(romFolder.absoluteFilePath(name));
        if (!QFileInfo(rom.fileName()).isFile() || !rom.open(QIODevice::ReadOnly) ||
            rom.size() != romSize || (osRom = rom.read(romSize)).size() != romSize)
            return QObject::tr("Could not read the model's OS ROM:\n%1").arg(rom.fileName());
    }
    const bool wd = snapshot.wd;
    int failedDrive = 0;
    const bool restored = wd ? RestoreIdle1770State(snapshot.wd1770, snapshot.wdDiscs, failedDrive)
                             : Restore8271Media(snapshot.discPaths, failedDrive);
    if (!restored) {
        const auto& disc = wd ? snapshot.wdDiscs[failedDrive].path : snapshot.discPaths[failedDrive];
        return QObject::tr("Could not load the state’s disc image for drive %1:\n%2")
            .arg(failedDrive).arg(QFile::decodeName(disc.c_str()));
    }
    for (int drive = 0; drive < 2; ++drive) {
        if (wd) FreeDiscImage(drive);
        else Close1770Disc(drive);
    }
    MachineType = snapshot.model;
    if (MachineType == Model::B) ModelBFloppyController = snapshot.modelBFdc;
    ConfigureFloppyController();
    if (!osRom.isEmpty()) std::memcpy(WholeRam + 0xc000, osRom.constData(), romSize);
    if (!snapshot.cmos.isEmpty())
        RTCSetCMOSData(snapshot.model, reinterpret_cast<const unsigned char*>(snapshot.cmos.constData()), 50);
    RTCChipEnable(false);
    RTCInit();
    RTCSetBootFilingSystem(snapshot.bootFilingSystem);

    SerialEjectTape();
    SerialReset();
    BeebReleaseAllKeys();
    mainWin->m_ShiftBooted = false;
    BeebMemInit(false, false);
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
        RomWritable[bank] = false;
        PALRom[bank].Type = PALRomType::none;
        PALRom[bank].Bank = 0;
    }
    Init6502Core();
    TubeType = snapshot.tube;
    if (armProcessor) InstallAcornArm(std::move(armProcessor));
    if (TubeType == TubeDevice::Acorn65C02) Init65C02Core();
    else if (TubeType == TubeDevice::TorchZ80) InitTorchTube();
    else {
        ResetTube();
        if (TubeType == TubeDevice::AcornZ80) Z80Init();
    }
    CyclesToInt = NO_TIMER_INT_DUE;
    SysVIAReset();
    UserVIAReset();
    AtoDInit();
    const bool audio = SoundEnabled;
    SoundReset();
    SoundChipReset();
    if (audio) SoundInit();
    Music5000Reset();
    Music5000Enabled = snapshot.music5000;
    JimRam::Select(JimRam::Card::None);
    JimRam::Select(snapshot.jimCard);
    if (snapshot.jimCard == JimRam::Card::Ram64K) {
        JimRam::Page = Byte(snapshot.jimRam, 0);
        for (unsigned index = 0; index < 256; ++index) {
            const auto* data = snapshot.jimRam.constData() + 1 + index * JimRam::PageSize;
            if (std::any_of(data, data + JimRam::PageSize, [](char value) { return value != 0; }))
                std::memcpy(JimRam::Pages[index].data(), data, JimRam::PageSize);
        }
    } else if (snapshot.jimCard != JimRam::Card::None) {
        JimRam::Page = Word(snapshot.jimRam, 1);
        for (qsizetype pos = 5; pos < snapshot.jimRam.size(); pos += jimPageRecord) {
            const auto index = Word(snapshot.jimRam, pos);
            std::memcpy(JimRam::Pages[index].data(), snapshot.jimRam.constData() + pos + 4,
                        JimRam::PageSize);
        }
    }
    if (Music5000Enabled) Music5000Init();

    // Apply ROM and RAM first. Video derives its pointers from the restored RAM.
    for (std::size_t i = 0; i < snapshot.chunks.size(); ++i) {
        auto* file = inputs[i].get();
        switch (snapshot.chunks[i].id) {
        case MemoryControl: LoadRomRegsUEF(file); break;
        case Memory: LoadMainMemUEF(file); break;
        case Shadow: LoadShadMemUEF(file); break;
        case Private: LoadPrivMemUEF(file); break;
        case FilingRam: LoadFileMemUEF(file); break;
        case SidewaysRam: LoadSWRamMemUEF(file); break;
        case SidewaysRom: LoadSWRomMemUEF(file); break;
        case PalRom: LoadPALRomEUF(file, snapshot.chunks[i].payload.size()); break;
        default: break;
        }
    }
    for (std::size_t i = 0; i < snapshot.chunks.size(); ++i) {
        const auto& chunk = snapshot.chunks[i];
        auto* file = inputs[i].get();
        switch (chunk.id) {
        case Cpu: Load6502UEF(file); break;
        case Via:
            if (UEFRead8(file) == 0) LoadSysVIAUEF(file, chunk.payload.size() == viaSize ? 15 : version);
            else LoadUserVIAUEF(file, version);
            break;
        case Video: LoadVideoUEF(file, version); break;
        case Sound: LoadSoundUEF(file); break;
        case Music5000: LoadMusic5000UEF(file, version); break;
        case Adc: LoadAtoDUEF(file); break;
        case Tube: LoadTubeUEF(file); break;
        case ParasiteCpu: Load65C02UEF(file, snapshot.hostCycles); break;
        case ParasiteRam: Load65C02MemUEF(file); break;
        case Z80Cpu: LoadZ80UEF(file); break;
        case Z80Runtime: LoadZ80RuntimeUEF(file); break;
        case Master512Cpu: master512CoPro.LoadState(file); break;
        default: break;
        }
    }
    TeletextInit();
    if (IsZ80Tube(TubeType) || TubeType == TubeDevice::AcornArm) UpdateInterrupts();
    if (sprowProcessor) {
        UpdateInterrupts();
        for (std::size_t i = 0; i < snapshot.chunks.size(); ++i) {
            if (snapshot.chunks[i].id == SprowArmState)
                sprowProcessor->LoadMintState(inputs[i].get());
        }
        InstallSprowArm(std::move(sprowProcessor));
    }
    if (snapshot.tape)
        InstallUEFTape(std::move(*snapshot.tape), std::move(snapshot.tapeMap), snapshot.tapePath.constData(),
                       snapshot.tapeSpeed, snapshot.tapeUnlock, snapshot.tapePosition, false);
    RedoMPTR();
    return {};
}
}

namespace {
// Inspect only the metadata chunks, skipping RAM and other device payloads.
StatePreview ReadStatePreview(const QString& path)
{
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly) ||
        file.size() > maxStateSize)
        return {};
    const auto header = file.read(12);
    if (header.size() != 12 || !header.startsWith(QByteArray(signature, sizeof(signature))) ||
        qFromLittleEndian<uint16_t>(header.constData() + 10) != version)
        return {};

    StatePreview preview;
    auto addMedia = [&](const QString& type, const QByteArray& name) {
        if (name.isEmpty()) return;
        const auto resolved = ResolveMedia(path, name);
        auto display = QFile::decodeName(name);
        display.replace(QLatin1Char('\\'), QLatin1Char('/'));
        display = QFileInfo(display).fileName();
        if (resolved.isEmpty())
            display = QObject::tr("%1 (missing)").arg(display);
        preview.media.append(QObject::tr("%1: %2").arg(type, display));
    };

    const auto size = file.size();
    for (int chunks = 0; file.pos() < size; ++chunks) {
        if (chunks == 4096) return {};
        const auto chunk = file.read(6);
        if (chunk.size() != 6) return {};
        const auto id = qFromLittleEndian<uint16_t>(chunk.constData());
        const auto length = Word(chunk, 2);
        if (length > size - file.pos()) return {};
        if (id != Machine && id != Floppy && id != IdleWd1770 && id != StoppedUefTape) {
            if (!file.seek(file.pos() + length)) return {};
            continue;
        }
        if (length > 2 * MAX_PATH + idleDiscDataSize + 22) return {};
        const auto block = file.read(length);
        if (block.size() != length) return {};
        if (id == Machine) {
            if (length < 5 || Byte(block, 0) >= MODEL_COUNT) return {};
            preview.model = QString::fromLatin1(GetModelName(static_cast<Model>(Byte(block, 0))));
        } else if (id == StoppedUefTape) {
            if (length <= 10 || length >= 10 + MAX_PATH || Byte(block, 0) != 1) return {};
            const auto name = block.mid(10);
            if (name.contains('\0')) return {};
            addMedia(QObject::tr("Tape"), name);
        } else {
            const bool wd = id == IdleWd1770;
            qsizetype pos = wd ? 10 : 0;
            if (wd && (length < 22 || Byte(block, 0) != 1)) return {};
            for (int drive = 0; drive < 2; ++drive) {
                if (wd) pos += 2; // Disc type and the legacy write-access flag.
                if (block.size() - pos < 4) return {};
                const auto bytes = Word(block, pos);
                pos += 4;
                if (bytes >= MAX_PATH || bytes > block.size() - pos) return {};
                const auto name = block.mid(pos, bytes);
                if (name.contains('\0')) return {};
                addMedia(QObject::tr("Drive %1").arg(drive), name);
                pos += bytes;
            }
            if (block.size() - pos != (wd ? 0 : idleDiscDataSize)) return {};
        }
    }
    return preview;
}

} // namespace

StatePreview PreviewMachineState(const QString& path)
{
    return ReadStatePreview(path);
}

// Return the standard host directory for Qt save states.
QString StateDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/BeebEmMint/BeebState";
}

// Serialize the running machine and write it to the chosen snapshot file.
QString SaveMachineState(const QString& path)
{
    QByteArray bytes;
    const auto error = Serialize(bytes);
    return error.isEmpty() ? WriteFile(path, bytes) : error;
}

// Validate the snapshot and media references before restoring them.
QString LoadMachineState(const QString& path)
{
    if (EconetEnabled) return QObject::tr("Turn off Econet before loading a state.");
    if (!CanChangeFloppyMedia())
        return QObject::tr("Wait for disc activity to finish before loading a state.");
    QByteArray bytes;
    auto error = ReadFile(path, bytes);
    if (!error.isEmpty()) return error;
    Snapshot snapshot;
    error = Parse(path, bytes, snapshot);
    if (!error.isEmpty()) return error;
    try {
        return Apply(snapshot);
    } catch (UEFStateResult) {
        return CannotRead(path);
    }
}

// Replace the main quick save, then rotate the previous saves through the backup slots.
QString SaveQuickState(const QString& directory)
{
    QByteArray bytes;
    auto error = Serialize(bytes);
    if (!error.isEmpty()) return error;
    if (!QDir().mkpath(directory)) return QObject::tr("Could not create the quick save folder:\n%1").arg(directory);
    const QDir dir(directory);
    const auto slot = dir.filePath("quicksave.uefstate");
    QByteArray old;
    if (QFileInfo::exists(slot)) {
        error = ReadFile(slot, old);
        if (!error.isEmpty()) return error;
    }
    error = WriteFile(slot, bytes);
    if (!error.isEmpty() || old.isEmpty()) return error;

    auto backup = [&](int number) { return dir.filePath(QStringLiteral("quicksave%1.uefstate").arg(number)); };
    for (int i = 1; i < 9; ++i) {
        const auto previous = backup(i + 1);
        if (!QFileInfo::exists(previous)) continue;
        QByteArray history;
        if (!ReadFile(previous, history).isEmpty() || !WriteFile(backup(i), history).isEmpty())
            return QObject::tr("Quick save was written, but the backup history could not be updated.");
    }
    if (!WriteFile(backup(9), old).isEmpty())
        return QObject::tr("Quick save was written, but the previous quick save could not be backed up.");
    return {};
}

// Restore the most recent quick save.
QString LoadQuickState(const QString& directory)
{
    const QDir dir(directory);
    const auto path = dir.filePath("quicksave.uefstate");
    return LoadMachineState(QFileInfo::exists(path) ? path : dir.filePath("quicksave.uef"));
}
