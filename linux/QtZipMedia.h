// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the Qt ZIP picker and the internal ZIP worker entry point.

#pragma once

#include <memory>

#include <QString>
#include <QTemporaryDir>

class QWidget;

inline constexpr auto ZipWorkerOption = "--internal-zip-worker";
// Handle an internal ZIP operation before the graphical application starts.
int RunZipWorker(int argc, char** argv);

// Recognise the temporary path used by read-only ZIP mounts.
inline bool IsZipMediaPath(const QString& path)
{
    return path.startsWith(QStringLiteral("/dev/shm/BeebEmMint-Archive-"));
}

// The member name and archive position identify even duplicate names.
struct ZipMediaMember {
    QString name;
    int index = -1;
};

// The caller owns the directory for as long as the selected image is mounted.
std::unique_ptr<QTemporaryDir> ChooseZipMedia(QWidget& parent, const QString& archive,
                                             bool tape, QString& path, QString& error,
                                             ZipMediaMember* member = nullptr);
