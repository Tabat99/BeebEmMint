// SPDX-License-Identifier: GPL-2.0-or-later
// Runs ZIP work in a child process, shows the archive member picker, and stores selected
// media on a RAM-backed filesystem.

#include "QtZipMedia.h"

#include "ZipMedia.h"

#include <QCoreApplication>

#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProgressDialog>
#include <QTimer>

#include <clocale>
#include <cstdio>
#include <stdexcept>

#include <linux/magic.h>
#include <sys/vfs.h>

namespace {

// Use a separate process so ZIP reads can be timed out while the event loop stays responsive.
bool RunZipHelper(QWidget& parent, const QStringList& arguments, QByteArray& output, QString& error)
{
    QProcess process;
    QEventLoop loop;
    QTimer timeout;
    timeout.setSingleShot(true);
    bool timedOut = false;
    QProgressDialog progress(QObject::tr("Reading ZIP media…"), QString(), 0, 0, &parent);
    progress.setCancelButton(nullptr);
    progress.setWindowFlag(Qt::WindowCloseButtonHint, false);
    progress.setWindowModality(Qt::ApplicationModal);
    QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit, Qt::QueuedConnection);
    QObject::connect(&process, &QProcess::errorOccurred, &loop, [&](QProcess::ProcessError problem) {
        if (problem == QProcess::FailedToStart) loop.quit();
    }, Qt::QueuedConnection);
    QObject::connect(&timeout, &QTimer::timeout, &process, [&] {
        timedOut = true;
        process.kill();
    });

    progress.show();
    timeout.start(30000);
    process.start(QCoreApplication::applicationFilePath(), QStringList{ZipWorkerOption} + arguments);
    loop.exec();
    if (timedOut)
        error = QObject::tr("Reading the ZIP archive timed out.");
    else if (process.error() == QProcess::FailedToStart)
        error = process.errorString();
    else if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        if (error.isEmpty()) error = QObject::tr("Could not read the ZIP archive.");
    } else {
        output = process.readAllStandardOutput();
        return true;
    }
    return false;
}

}

// Prompt for a supported ZIP member and extract it into a RAM-backed directory.
std::unique_ptr<QTemporaryDir> ChooseZipMedia(QWidget& parent, const QString& archive,
                                             bool tape, QString& path, QString& error,
                                             ZipMediaMember* member)
{
    if (!QFileInfo(archive).isFile()) {
        error = QObject::tr("Choose a readable ZIP file.");
        return {};
    }
    const auto kind = tape ? QStringLiteral("tape") : QStringLiteral("disc");
    QByteArray output;
    ZipMediaMember selection;
    if (member && member->index >= 0) {
        selection = *member;
    } else {
        if (!RunZipHelper(parent, {"list", kind, archive}, output, error))
            return {};
        const auto entries = QJsonDocument::fromJson(output).array();
        if (entries.isEmpty()) {
            error = QObject::tr("No supported images were found in this ZIP archive.");
            return {};
        }

        QStringList choices;
        for (const auto& entry : entries) {
            const auto name = entry.toObject().value("name").toString();
            choices.append(QStringLiteral("%1. %2").arg(choices.size() + 1).arg(name));
        }
        QInputDialog picker(&parent);
        picker.setWindowTitle(QObject::tr("Choose image from ZIP"));
        picker.setLabelText(QObject::tr("Image in %1").arg(QFileInfo(archive).fileName()));
        picker.setOption(QInputDialog::UseListViewForComboBoxItems);
        picker.setComboBoxItems(choices);
        picker.setTextValue(choices.front());
        picker.resize(560, 350);
        if (picker.exec() != QDialog::Accepted) return {};
        const auto row = choices.indexOf(picker.textValue());
        if (row < 0) return {};
        const auto selected = entries.at(row).toObject();
        selection = {selected.value("name").toString(), selected.value("index").toInt()};
    }

    // Require a RAM-backed filesystem before creating the temporary media file.
    struct statfs info{};
    if (statfs("/dev/shm", &info) != 0 || info.f_type != TMPFS_MAGIC) {
        error = QObject::tr("ZIP media needs a RAM-backed /dev/shm folder.");
        return {};
    }
    auto storage = std::make_unique<QTemporaryDir>(QStringLiteral("/dev/shm/BeebEmMint-Archive-XXXXXX"));
    if (!storage->isValid()) {
        error = QObject::tr("Could not allocate space for the ZIP image in /dev/shm.");
        return {};
    }
    path = QDir(storage->path()).filePath(QFileInfo(selection.name).fileName());
    if (!RunZipHelper(parent, {"extract", kind, archive,
                               QString::number(selection.index), selection.name, path},
                      output, error))
        return {};
    if (!QFile::setPermissions(path, QFileDevice::ReadOwner)) {
        error = QObject::tr("Could not make the ZIP image read-only.");
        return {};
    }
    if (member) *member = selection;
    return storage;
}

// Handle an internal ZIP operation before the graphical application starts.
int RunZipWorker(int argc, char** argv)
{
    std::setlocale(LC_CTYPE, "");
    try {
        if (argc == 3 && QByteArray(argv[0]) == "hard-drive") {
            ZipMedia::ImportHardDrives(argv[1], argv[2]);
            return 0;
        }
        if (argc != 3 && argc != 6) throw std::runtime_error("Invalid ZIP operation.");
        const QByteArray operation(argv[0]);
        const QByteArray kindName(argv[1]);
        if (kindName != "disc" && kindName != "tape")
            throw std::runtime_error("Invalid ZIP media type.");
        const auto kind = kindName == "tape" ? ZipMedia::Kind::Tape : ZipMedia::Kind::Disc;
        if (argc == 3 && operation == "list") {
            QJsonArray entries;
            for (const auto& member : ZipMedia::List(argv[2], kind)) {
                entries.append(QJsonObject{{"index", static_cast<int>(member.index)},
                                            {"name", QString::fromStdString(member.name)}});
            }
            const auto output = QJsonDocument(entries).toJson(QJsonDocument::Compact);
            return std::fwrite(output.constData(), 1, output.size(), stdout) ==
                   static_cast<std::size_t>(output.size()) && std::fflush(stdout) == 0 ? 0 : 1;
        }
        if (argc == 6 && operation == "extract") {
            bool ok = false;
            const auto index = QByteArray(argv[3]).toUInt(&ok);
            if (!ok) throw std::runtime_error("Invalid ZIP member index.");
            const auto name = QString::fromLocal8Bit(argv[4]).toStdString();
            ZipMedia::Extract(argv[2], kind, {index, name}, argv[5]);
            return 0;
        }
        throw std::runtime_error("Invalid ZIP operation.");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
