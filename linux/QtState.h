// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the Qt save-state and quick-save operations.

#pragma once
#include <QString>
#include <QStringList>

struct StatePreview {
    QString model;
    QStringList media;
};

// Read the model and media references without loading or changing the machine.
StatePreview PreviewMachineState(const QString& path);

// Return the standard host directory for Qt save states.
QString StateDirectory();
// Serialize the running machine and write it to the chosen snapshot file.
QString SaveMachineState(const QString& path);
// Validate the snapshot and media references before restoring them.
QString LoadMachineState(const QString& path);
// Save the current machine and rotate the quick-save backups.
QString SaveQuickState(const QString& directory);
// Restore the most recent quick save.
QString LoadQuickState(const QString& directory);
