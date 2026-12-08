// SPDX-License-Identifier: GPL-2.0-or-later
// Manages Qt floppy image creation and write protection, plus DFS catalogue operations and
// file transfers.

#include "QtDisc.h"
#include "QtZipMedia.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QSaveFile>
#include <QSet>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QObject>

#include "Host.h"
#include "BeebMem.h"
#include "Machine.h"
#include "Disc8271.h"
#include "DiscInfo.h"
#include "Disc1770.h"

// Compare backing files by identity so links to a mounted image also match.
bool IsDiscMountedInDrive(const QString& path, int drive)
{
    if (!DiscInfo[drive].Loaded) return false;
    const QFileInfo mounted(QFile::decodeName(DiscInfo[drive].FileName));
    const QFileInfo chosen(path);
    if (mounted.absoluteFilePath() == chosen.absoluteFilePath()) return true;
    std::error_code error;
    return std::filesystem::equivalent(QFile::encodeName(mounted.absoluteFilePath()).constData(),
                                       QFile::encodeName(chosen.absoluteFilePath()).constData(), error);
}

// Query write access through the active floppy controller.
bool IsMountedDiscWritable(int drive)
{
    return DiscInfo[drive].Loaded && (NativeFDC ? IsDiscWritable(drive) : DWriteable[drive]);
}

// Use the active controller's own write-protection mechanism.
QString SetDiscWriteProtection(int drive, bool protect)
{
    if (!CanChangeFloppyMedia())
        return QObject::tr("Try again after the disc activity finishes.");
    const auto& info = DiscInfo[drive];
    if (!info.Loaded)
        return QObject::tr("There is no image in this drive.");
    if (!protect) {
        if (info.Type == DiscType::FSD)
            return QObject::tr("FSD images are read-only.");
        const auto path = QFile::decodeName(info.FileName);
        if (IsZipMediaPath(path))
            return QObject::tr("Images opened from ZIP archives are read-only.");
        if (IsDiscMountedInDrive(path, 1 - drive))
            return QObject::tr("Eject this image from the other drive before enabling writes.");
        if (NativeFDC && !Disc8271HasValidDFSCatalogue(drive))
            return QObject::tr("This image does not have a valid DFS catalogue. It remains write-protected.");
        if (NativeFDC) {
            QFile file(path);
            if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadWrite | QIODevice::ExistingOnly))
                return QObject::tr("Could not open this image for writing:\n%1").arg(path);
        }
    }
    if (!NativeFDC) {
        if (!Set1770DiscWritable(drive, !protect)) {
            const auto path = QFile::decodeName(info.FileName);
            return protect ? QObject::tr("Could not reopen this image read-only:\n%1").arg(path)
                           : QObject::tr("Could not open this image for writing:\n%1").arg(path);
        }
        return {};
    }
    DiscWriteEnable(drive, !protect);
    return {};
}

// Create and mount an empty image with the selected disc geometry.
QString CreateDiscImage(BeebWin& host, const QString& path, int drive, int adfsTracks)
{
    if (!CanChangeFloppyMedia())
        return QObject::tr("Try again after the disc activity finishes.");
    const QFileInfo info(path);
    const auto suffix = info.suffix().toLower();
    if (MachineType == Model::MasterET)
        return QObject::tr("Master ET has no floppy controller.");
    if (adfsTracks) {
        if (!UsesWd1770(MachineType))
            return QObject::tr("ADFS discs require a BBC Model B Plus or Master 128.");
        const auto expected = adfsTracks == 160 ? QStringLiteral("adl") : QStringLiteral("adf");
        if (suffix != expected)
            return QObject::tr("The selected ADFS format requires a .%1 filename.").arg(expected);
    } else if (suffix != "ssd" && suffix != "dsd") {
        return QObject::tr("The new DFS image must have an .ssd or .dsd extension.");
    }
    const auto destination = info.absoluteFilePath();
    const auto local = QFile::encodeName(destination);
    if (local.size() >= MAX_PATH)
        return QObject::tr("The disc image path is too long.");
    if (IsDiscMountedInDrive(destination, 0) || IsDiscMountedInDrive(destination, 1))
        return QObject::tr("This image is already mounted.");

    QByteArray catalogue;
    if (adfsTracks) {
        BlankADFSImage blank;
        if (!BuildBlankADFSImage(adfsTracks, blank))
            return QObject::tr("Unsupported ADFS disc geometry.");
        catalogue = QByteArray(reinterpret_cast<const char*>(blank.data()), blank.size());
    } else {
        constexpr int sectorSize = 256;
        constexpr int sectorsPerSide = 800;
        const bool doubleSided = suffix == "dsd";
        // BeebEm creates only the first catalogue sectors. DFS writes extend the image as needed.
        catalogue = QByteArray(sectorSize * (doubleSided ? 12 : 2), '\0');
        catalogue[sectorSize + 6] = char(sectorsPerSide >> 8);
        catalogue[sectorSize + 7] = char(sectorsPerSide & 0xff);
        if (doubleSided) {
            catalogue[11 * sectorSize + 6] = catalogue[sectorSize + 6];
            catalogue[11 * sectorSize + 7] = catalogue[sectorSize + 7];
        }
    }

    QFile image(destination);
    if (!image.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return QObject::tr("Could not create a new disc image at:\n%1\nChoose an unused filename.").arg(destination);
    const bool written = image.write(catalogue) == catalogue.size() && image.flush();
    image.close();
    if (!written || image.error() != QFile::NoError) {
        image.remove();
        return QObject::tr("Could not write the disc catalogue:\n%1").arg(destination);
    }

    std::string error;
    if (!MountDisc(host, local.constData(), drive, &error))
        return QObject::tr("The image was created but could not be mounted:\n%1").arg(QString::fromStdString(error));
    return SetDiscWriteProtection(drive, false);
}

namespace {
constexpr qint64 maxDFSImage = 2 * 80 * DFS_SECTORS_PER_TRACK * DFS_SECTOR_SIZE;

// Return the number of sides available in the mounted disc image.
int DiscHeads(int drive)
{
    const auto& info = DiscInfo[drive];
    return info.Type == DiscType::DSD || info.DoubleSidedSSD ? 2 : 1;
}

// Check the DFS catalogue and make sure its file extents fit within the image.
bool ValidCatalogue(const DFS_DISC_CATALOGUE& catalogue)
{
    if ((catalogue.numSectors != 400 && catalogue.numSectors != 800) ||
        catalogue.numFiles < 0 || catalogue.numFiles > (catalogue.watford62 ? 62 : 31))
        return false;
    int next = catalogue.watford62 ? 4 : 2;
    for (int index = 0; index < catalogue.numFiles; ++index) {
        const auto& file = catalogue.fileAttrs[index];
        if (!file.filename[0] || file.length < 0 ||
            file.startSector < next || file.startSector > catalogue.numSectors)
            return false;
        next = file.startSector + (file.length + DFS_SECTOR_SIZE - 1) / DFS_SECTOR_SIZE;
        if (next > catalogue.numSectors) return false;
    }
    return true;
}

// Commit the edited image through a temporary file in the same directory.
bool ReplaceImage(const QString& path, const QByteArray& bytes)
{
    QSaveFile dest(path);
    return dest.open(QIODevice::WriteOnly) && dest.write(bytes) == bytes.size() && dest.commit();
}
}

// Report whether the slot refers to a mounted DFS-compatible disc side.
bool HasDFSDisc(int slot)
{
    const int drive = slot % 2;
    const auto& info = DiscInfo[drive];
    return info.Loaded && (info.Type == DiscType::SSD || info.Type == DiscType::DSD) &&
           slot / 2 < DiscHeads(drive);
}

// Check whether a DFS transfer can safely access the mounted drive.
static QString CheckDFSTransfer(int drive)
{
    if (!CanChangeFloppyMedia())
        return QObject::tr("Try again after the disc activity finishes.");
    if (!NativeFDC && !Check1770DiscBackingFile(drive))
        return QObject::tr("The mounted image could not be read or has moved. Eject it and mount it again.");
    return {};
}

// Read and validate the catalogue for the requested DFS disc side.
QString ReadDFSCatalogue(int slot, DFS_DISC_CATALOGUE& catalogue)
{
    if (!HasDFSDisc(slot)) return QObject::tr("There is no DFS image in disc %1.").arg(slot);
    const int drive = slot % 2;
    const auto check = CheckDFSTransfer(drive);
    if (!check.isEmpty()) return check;
    if (!dfs_get_catalogue(DiscInfo[drive].FileName, DiscHeads(drive), slot / 2, &catalogue) ||
        !ValidCatalogue(catalogue))
        return QObject::tr("Could not read a valid DFS catalogue from disc %1.").arg(slot);
    return {};
}

// Prepare the DFS edit on a staging copy before replacing the mounted image.
QString ImportDFSFiles(BeebWin& host, int slot, const QStringList& files)
{
    const int drive = slot % 2;
    if (!HasDFSDisc(slot) || !IsMountedDiscWritable(drive))
        return QObject::tr("Mount a writable DFS image in disc %1 before importing.").arg(slot);
    if (files.isEmpty()) return {};
    const auto check = CheckDFSTransfer(drive);
    if (!check.isEmpty()) return check;

    const auto path = QFile::decodeName(DiscInfo[drive].FileName);
    const int heads = DiscHeads(drive);
    const int side = slot / 2;
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly))
        return QObject::tr("Could not read disc image:\n%1").arg(path);
    const auto original = source.read(maxDFSImage + 1);
    if (source.error() != QFileDevice::NoError || !source.atEnd() || original.size() > maxDFSImage)
        return QObject::tr("Could not read a complete DFS disc image.");
    source.close();

    QTemporaryFile stage(QDir(QFileInfo(path).absolutePath()).filePath(
        ".beebemmint-import-XXXXXX." + QFileInfo(path).suffix()));
    if (!stage.open() || stage.write(original) != original.size() || !stage.flush())
        return QObject::tr("Could not prepare a temporary disc image for import.");
    const auto temporary = QFile::encodeName(stage.fileName());
    stage.close();
    DFS_DISC_CATALOGUE catalogue{};
    if (!dfs_get_catalogue(temporary.constData(), heads, side, &catalogue) || !ValidCatalogue(catalogue))
        return QObject::tr("Could not read a valid DFS catalogue from disc %1.").arg(slot);

    QSet<QString> seen;
    for (QString pathToImport : files) {
        if (pathToImport.endsWith(".inf", Qt::CaseInsensitive)) pathToImport.chop(4);
        const QFileInfo entry(pathToImport);
        const auto canonical = entry.canonicalFilePath();
        if (!entry.isFile() || canonical.isEmpty())
            return QObject::tr("The host file is missing:\n%1").arg(pathToImport);
        if (seen.contains(canonical)) continue;
        seen.insert(canonical);

        const auto name = QFile::encodeName(entry.fileName());
        const auto folder = QFile::encodeName(entry.absolutePath());
        char error[DFS_ERROR_SIZE]{};
        if (!dfs_import_file(temporary.constData(), heads, side, &catalogue, name.constData(),
                             folder.constData(), error))
            return QFile::decodeName(error);
    }

    QFile result(stage.fileName());
    if (!result.open(QIODevice::ReadOnly))
        return QObject::tr("Could not read the staged disc image.");
    const auto updated = result.read(maxDFSImage + 1);
    if (result.error() != QFileDevice::NoError || !result.atEnd() || updated.size() > maxDFSImage)
        return QObject::tr("Could not verify the staged disc image.");
    const auto commitCheck = CheckDFSTransfer(drive);
    if (!commitCheck.isEmpty()) return commitCheck;
    if (!ReplaceImage(path, updated))
        return QObject::tr("Could not save the updated image:\n%1").arg(path);

    std::string mountError;
    const auto local = QFile::encodeName(path);
    if (!MountDisc(host, local.constData(), drive, &mountError) ||
        !SetDiscWriteProtection(drive, false).isEmpty()) {
        if (!ReplaceImage(path, original) || !MountDisc(host, local.constData(), drive)) {
            EjectDisc(drive);
            return QObject::tr("The updated image could not be remounted or rolled back. The drive was ejected.");
        }
        SetDiscWriteProtection(drive, false);
        return QObject::tr("The updated image could not be remounted. The original image was restored.");
    }
    return {};
}

// Extract selected DFS files and their metadata to a host directory.
QString ExportDFSFiles(int slot, const DFS_DISC_CATALOGUE& catalogue, const QList<int>& entries,
                       const QString& folder)
{
    if (!HasDFSDisc(slot) || !ValidCatalogue(catalogue))
        return QObject::tr("Could not read a valid DFS catalogue from disc %1.").arg(slot);
    if (entries.isEmpty()) return {};
    const int drive = slot % 2;
    const auto check = CheckDFSTransfer(drive);
    if (!check.isEmpty()) return check;
    const int side = slot / 2;
    const QDir output(folder);
    QTemporaryDir stage(output.filePath(".beebemmint-export-XXXXXX"));
    if (!stage.isValid()) return QObject::tr("Could not prepare the export folder.");

    QStringList outputs;
    for (int index : entries) {
        if (index < 0 || index >= catalogue.numFiles)
            return QObject::tr("The file selection is no longer valid.");
        const auto& entry = catalogue.fileAttrs[index];
        const auto name = QFile::decodeName(BeebToLocalFileName(
            std::string(1, entry.directory) + "." + entry.filename).c_str());
        const auto info = name + ".inf";
        if (name == "." || name == ".." || outputs.contains(name) || outputs.contains(info) ||
            QFileInfo::exists(output.filePath(name)) || QFileInfo::exists(output.filePath(info)))
            return QObject::tr("An export filename already exists or is ambiguous:\n%1").arg(name);
        char error[DFS_ERROR_SIZE]{};
        const auto path = QFile::encodeName(stage.filePath(name));
        if (!dfs_export_file(DiscInfo[drive].FileName, DiscHeads(drive), side, &entry, path.constData(), error))
            return QFile::decodeName(error);
        outputs.append(name);
        outputs.append(info);
    }

    QStringList created;
    for (const auto& name : outputs) {
        const auto destination = output.filePath(name);
        if (!QFile::copy(stage.filePath(name), destination)) {
            for (const auto& file : created) QFile::remove(file);
            return QObject::tr("Could not create export file:\n%1").arg(destination);
        }
        created.append(destination);
    }
    return {};
}
