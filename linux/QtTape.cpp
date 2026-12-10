// SPDX-License-Identifier: GPL-2.0-or-later
// Runs the Qt cassette menus and transport controls, including recording saves and read-
// only ZIP mounts.

#include "QtTape.h"
#include "QtZipMedia.h"
#include "QtMenus.h"

#include <algorithm>

#include <QActionGroup>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSaveFile>
#include <QTemporaryFile>
#include <QTimer>
#include <QVBoxLayout>

#include "Csw.h"
#include "Serial.h"
#include "Sound.h"
#include "Uef.h"

// Create the Qt cassette controller for the parent window.
QtTape::QtTape(QWidget& parent) : parent(parent) {}
// Release the tape controls and any temporary ZIP storage.
QtTape::~QtTape() = default;

// Connect tape, rewind, and cassette speed actions to the core.
void QtTape::BindMenus(QtMenus& menus)
{
    auto* load = menus.Action("IDM_LOADTAPE");
    QObject::connect(load, &QAction::triggered, &parent, [this] { ChooseFile(); });
    rewindAction = menus.Action("IDM_REWINDTAPE");
    QObject::connect(rewindAction, &QAction::triggered, &parent, [this] { RewindTape(); UpdateTransport(); });
    unlockAction = menus.Action("IDM_UNLOCKTAPE");
    unlockAction->setCheckable(true);
    QObject::connect(unlockAction, &QAction::toggled, &parent, [this](bool enabled) {
        SetUnlockTape(enabled);
        Refresh();
    });
    auto* control = menus.Action("IDM_TAPECONTROL");
    QObject::connect(control, &QAction::triggered, &parent, [this] { ShowControls(); });
    auto* audio = menus.Action("IDM_TAPESOUND");
    audio->setCheckable(true);
    audio->setChecked(TapeSoundEnabled);
    QObject::connect(audio, &QAction::toggled, &parent, [](bool enabled) { TapeSoundEnabled = enabled; });

    speeds = new QActionGroup(&parent);
    const char* ids[] = {"IDM_TAPE_NORMAL", "IDM_TAPE_MSLOW", "IDM_TAPE_MFAST", "IDM_TAPE_FAST"};
    for (int i = 0; i < TAPE_CLOCK_SPEED_COUNT; ++i) {
        auto* action = speeds->addAction(menus.Action(ids[i]));
        action->setCheckable(true);
        action->setData(TapeClockSpeeds[i]);
        action->setChecked(TapeClockSpeeds[i] == TapeState.ClockSpeed);
    }
    QObject::connect(speeds, &QActionGroup::triggered, &parent, [this](QAction* action) {
        const int requested = action->data().toInt();
        SetTapeSpeed(requested);
        if (TapeState.ClockSpeed != requested) {
            for (auto* option : speeds->actions())
                option->setChecked(option->data().toInt() == TapeState.ClockSpeed);
            QMessageBox::warning(&parent, QObject::tr("Tape Speed"),
                                 QObject::tr("This tape cannot be played at the chosen speed."));
        }
        Refresh();
    });
    Refresh();
}

// Open a UEF or CSW cassette and refresh the transport controls.
bool QtTape::Load(const QString& path, QString& error)
{
    const QFileInfo file(path);
    const bool csw = file.suffix().compare("csw", Qt::CaseInsensitive) == 0;
    if (!csw && file.suffix().compare("uef", Qt::CaseInsensitive) != 0) {
        error = QObject::tr("Choose a UEF or CSW cassette image.");
        return false;
    }
    if (!file.isFile()) {
        error = QObject::tr("Could not open tape image:\n%1").arg(path);
        return false;
    }
    const auto name = QFile::encodeName(file.absoluteFilePath());
    if (csw) {
        if (LoadCSWTape(name.constData()) != CSWResult::Success) {
            error = QObject::tr("Could not read CSW tape. Choose a CSW 1.x RLE or 2.x RLE/Z-RLE image.\n%1").arg(path);
            return false;
        }
    } else {
        const auto result = LoadUEFTape(name.constData());
        if (result != UEFResult::Success) {
            error = result == UEFResult::NotTape
                ? QObject::tr("This UEF is not a cassette image. Use File → Load State for snapshots.")
                : QObject::tr("Could not read UEF tape:\n%1").arg(path);
            return false;
        }
    }
    Refresh();
    return true;
}

// Write the recording to a temporary file before committing it to the requested path.
bool QtTape::SaveRecording(const QString& path, QString& error)
{
    SerialStopTapeRecording();
    if (!SerialTapeIsModified()) return false;
    const auto name = QFile::encodeName(QFileInfo(path).absoluteFilePath());
    QTemporaryFile encoded;
    QSaveFile destination(path);
    auto fail = [&] {
        error = QObject::tr("Could not save the recording to %1. The recording is still mounted.").arg(path);
        Refresh();
        return false;
    };
    if (name.size() >= int(sizeof TapeFileName) || !encoded.open()) return fail();
    encoded.close();
    if (UEFFile.Save(QFile::encodeName(encoded.fileName()).constData(), false) != UEFResult::Success ||
        !encoded.open() || !destination.open(QIODevice::WriteOnly))
        return fail();
    while (!encoded.atEnd()) {
        const auto bytes = encoded.read(65536);
        if (bytes.isEmpty() || destination.write(bytes) != bytes.size()) return fail();
    }
    if (!destination.commit()) return fail();
    UEFFile.MarkSaved();
    std::copy(name.constBegin(), name.constEnd(), TapeFileName);
    TapeFileName[name.size()] = 0;
    Refresh();
    return true;
}

// Prompt for the destination of the current tape recording.
bool QtTape::ChooseSave()
{
    QFileDialog chooser(&parent, QObject::tr("Save Tape"),
                        TapeFileName[0] ? QFile::decodeName(TapeFileName) : lastFolder,
                        QObject::tr("UEF cassette images (*.uef)"));
    chooser.setAcceptMode(QFileDialog::AcceptSave);
    chooser.setDefaultSuffix("uef");
    if (chooser.exec() != QDialog::Accepted) return false;
    QString error;
    const auto path = chooser.selectedFiles().front();
    if (SaveRecording(path, error)) {
        lastFolder = QFileInfo(path).absolutePath();
        return true;
    }
    QMessageBox::warning(&parent, QObject::tr("Save Tape"), error);
    return false;
}

// Let the user keep or discard an unsaved recording before changing media.
bool QtTape::ConfirmReplace()
{
    SerialStopTapeRecording();
    Refresh();
    if (!SerialTapeIsModified()) return true;
    const auto answer = QMessageBox::question(&parent, QObject::tr("Save Tape"),
        QObject::tr("Save the current cassette recording?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    return answer == QMessageBox::Discard || (answer == QMessageBox::Save && ChooseSave());
}

// Choose a UEF, CSW, or ZIP archive and load the selected cassette.
void QtTape::ChooseFile()
{
    const auto path = QFileDialog::getOpenFileName(&parent, QObject::tr("Load Tape"),
        !lastFolder.isEmpty() && QDir(lastFolder).exists() ? lastFolder : QFile::decodeName(TapeFileName),
        QObject::tr("Cassette images and ZIP archives (*.uef *.UEF *.csw *.CSW *.zip *.ZIP)"));
    if (path.isEmpty()) return;
    QString error;
    if (!Open(path, error) && !error.isEmpty())
        QMessageBox::warning(&parent, QObject::tr("Load Tape"), error);
}

// Open the original source and keep any extracted tape alive until eject.
bool QtTape::Open(const QString& path, QString& error, ZipMediaMember* member)
{
    error.clear();
    QString image = path;
    ZipMediaMember selection = member ? *member : ZipMediaMember{};
    std::unique_ptr<QTemporaryDir> storage;
    if (QFileInfo(path).suffix().compare("zip", Qt::CaseInsensitive) == 0) {
        storage = ChooseZipMedia(parent, path, true, image, error, &selection);
        if (!storage) return false;
    }
    if (!ConfirmReplace() || !Load(image, error)) return false;
    zipTape = std::move(storage);
    lastFolder = QFileInfo(path).absolutePath();
    if (mediaOpened) mediaOpened(path, selection);
    return true;
}

// Create or show the cassette transport controls and tape map.
void QtTape::ShowControls()
{
    if (!dialog) {
        dialog = std::make_unique<QDialog>(&parent);
        dialog->setWindowTitle(QObject::tr("BeebEm Tape Control"));
        dialog->resize(520, 430);
        auto* layout = new QVBoxLayout(dialog.get());
        auto* row = new QHBoxLayout;
        layout->addLayout(row);
        map = new QListWidget;
        row->addWidget(map, 1);
        auto* buttons = new QVBoxLayout;
        row->addLayout(buttons);
        auto button = [&](const QString& name) {
            auto* result = new QPushButton(name);
            buttons->addWidget(result);
            return result;
        };
        QObject::connect(button(QObject::tr("Load Tape")), &QPushButton::clicked, dialog.get(), [this] { ChooseFile(); });
        QObject::connect(button(QObject::tr("New Tape")), &QPushButton::clicked, dialog.get(), [this] {
            if (ConfirmReplace()) { SerialNewTape(); Refresh(); }
        });
        play = button(QObject::tr("Play"));
        record = button(QObject::tr("Record"));
        rewind = button(QObject::tr("Rewind"));
        stop = button(QObject::tr("Stop"));
        eject = button(QObject::tr("Eject"));
        unlock = new QCheckBox(QObject::tr("Unlock"));
        buttons->addWidget(unlock);
        buttons->addStretch();

        filename = new QLabel;
        filename->setTextFormat(Qt::PlainText);
        filename->setWordWrap(true);
        state = new QLabel;
        layout->addWidget(filename);
        layout->addWidget(state);

        QObject::connect(play, &QPushButton::clicked, dialog.get(), [this] { SerialPlayTape(); UpdateTransport(); });
        QObject::connect(rewind, &QPushButton::clicked, dialog.get(), [this] { RewindTape(); UpdateTransport(); });
        QObject::connect(record, &QPushButton::clicked, dialog.get(), [this] { SerialRecordTape(); UpdateTransport(); });
        QObject::connect(stop, &QPushButton::clicked, dialog.get(), [this] {
            SerialStopTapeRecording();
            SerialStopTape();
            Refresh();
            if (SerialTapeIsModified()) ChooseSave();
        });
        QObject::connect(eject, &QPushButton::clicked, dialog.get(), [this] { if (ConfirmReplace()) { SerialEjectTape(); Refresh(); } });
        QObject::connect(unlock, &QCheckBox::toggled, unlockAction, &QAction::setChecked);
        QObject::connect(map, &QListWidget::itemActivated, dialog.get(), [this](QListWidgetItem* item) {
            SetTapePosition(item->data(Qt::UserRole).toInt());
            UpdateTransport();
        });
        auto* timer = new QTimer(dialog.get());
        QObject::connect(timer, &QTimer::timeout, dialog.get(), [this] {
            if (dialog->isVisible()) UpdateTransport();
        });
        timer->start(150);
    }
    Refresh();
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

// Drop temporary ZIP storage as soon as its tape is no longer loaded.
void QtTape::Refresh()
{
    if (zipTape && (SerialGetTapeState() == SerialTapeState::NoTape ||
                    !QFile::decodeName(TapeFileName).startsWith(zipTape->path() + '/')))
        zipTape.reset();
    const QSignalBlocker block(unlockAction);
    unlockAction->setChecked(TapeState.Unlock);
    for (auto* option : speeds->actions())
        option->setChecked(option->data().toInt() == TapeState.ClockSpeed);
    if (map) {
        map->clear();
        for (const auto& entry : TapeMap) {
            auto* item = new QListWidgetItem(QString::fromLatin1(entry.desc.c_str()), map);
            item->setData(Qt::UserRole, entry.time);
        }
        const QSignalBlocker blockBox(unlock);
        unlock->setChecked(TapeState.Unlock);
    }
    UpdateTransport();
}

// Update transport buttons and labels for the current cassette state.
void QtTape::UpdateTransport()
{
    const auto status = SerialGetTapeState();
    const bool loaded = status != SerialTapeState::NoTape;
    const bool playing = status == SerialTapeState::Playing;
    const bool recording = status == SerialTapeState::Recording;
    const bool csw = loaded && !SerialTapeIsUef();
    speeds->setEnabled(!csw && !recording);
    unlockAction->setEnabled(!csw && !recording);
    rewindAction->setEnabled(loaded && !recording);
    if (!dialog) return;
    unlock->setEnabled(!csw && !recording);
    play->setEnabled(loaded && !playing && !recording);
    const auto path = QFile::decodeName(TapeFileName);
    const bool fromZip = IsZipMediaPath(path);
    record->setEnabled(loaded && !csw && !recording && !fromZip);
    map->setEnabled(!recording);
    stop->setEnabled(playing || recording || SerialTapeIsModified());
    rewind->setEnabled(loaded && !recording);
    eject->setEnabled(loaded);
    auto displayName = QObject::tr("None");
    if (loaded) {
        displayName = path.isEmpty() ? QObject::tr("(Untitled)") : path;
        if (fromZip) displayName = QObject::tr("%1 (read-only)").arg(QFileInfo(path).fileName());
    }
    filename->setText(QObject::tr("Tape File: %1").arg(displayName));
    if (recording) {
        state->setText(QObject::tr("State: Recording"));
    } else if (csw) {
        state->setText(QObject::tr("State: %1   Position: %2 / %3 s")
            .arg(playing ? QObject::tr("Playing") : QObject::tr("Stopped"))
            .arg(CSWElapsedSeconds(), 0, 'f', 1).arg(CSWDurationSeconds(), 0, 'f', 1));
    } else if (loaded) {
        const double seconds = SerialGetTapeClock() / static_cast<double>(TapeState.ClockSpeed);
        state->setText(QObject::tr("State: %1   Position: %2 s")
            .arg(playing ? QObject::tr("Playing") : QObject::tr("Stopped")).arg(seconds, 0, 'f', 1));
    } else {
        state->setText(QObject::tr("State: No Tape"));
    }
}
