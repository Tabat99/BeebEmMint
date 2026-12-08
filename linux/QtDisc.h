// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the Qt disk image and DFS operations used by the File menu.

#pragma once
#include <QString>

class BeebWin;

// Query write access through the active floppy controller.
bool IsMountedDiscWritable(int drive);
// Change write protection when the image and controller allow it.
QString SetDiscWriteProtection(int drive, bool protect);
// Create and mount an empty image with the selected disc geometry.
QString CreateDiscImage(BeebWin& host, const QString& path, int drive, int adfsTracks = 0);
// Check whether the requested drive uses the same backing file.
bool IsDiscMountedInDrive(const QString& path, int drive);

#include <QStringList>
#include <QList>
#include "DiscEdit.h"

// DFS slot numbers interleave the drives: 0 and 2 use drive 0, 1 and 3 use drive 1.
bool HasDFSDisc(int slot);
// Read and validate the catalogue for the requested DFS disc side.
QString ReadDFSCatalogue(int slot, DFS_DISC_CATALOGUE& catalogue);
// Copy host files into a staged DFS disc image and commit the result.
QString ImportDFSFiles(BeebWin& host, int slot, const QStringList& files);
// Extract selected DFS files and their metadata to a host directory.
QString ExportDFSFiles(int slot, const DFS_DISC_CATALOGUE& catalogue, const QList<int>& entries,
                       const QString& folder);
