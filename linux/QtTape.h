// SPDX-License-Identifier: GPL-2.0-or-later
// Defines the Qt cassette controller and the lifetime of its controls and mounted ZIP
// image.

#pragma once
#include <functional>
#include <memory>
#include <QString>

class QDialog;
class QTemporaryDir;
class QAction;
class QActionGroup;
class QLabel;
class QListWidget;
class QCheckBox;
class QPushButton;
class QtMenus;
class QWidget;
struct ZipMediaMember;

// Connects tape menus and transport controls to the core serial cassette state.
class QtTape {
public:
    // Create the Qt cassette controller for the parent window.
    explicit QtTape(QWidget& parent);
    // Release the tape controls and any temporary ZIP storage.
    ~QtTape();
    // Connect tape, rewind, and cassette speed actions to the core.
    void BindMenus(QtMenus& menus);
    // Synchronise the tape map and controls with the guest cassette state.
    void Refresh();
    // Resolve unsaved cassette changes before replacing or ejecting the tape.
    bool ConfirmReplace();
    // Return the last folder used to open a cassette.
    const QString& LastFolder() const { return lastFolder; }
    // Remember the folder used to open a cassette.
    void SetLastFolder(const QString& folder) { lastFolder = folder; }
    // Commit the current cassette recording to a UEF file.
    bool SaveRecording(const QString& path, QString& error);
    // Open a UEF or CSW cassette and refresh the transport controls.
    bool Load(const QString& path, QString& error);
    // Open a tape or a particular ZIP member and report the original source.
    bool Open(const QString& path, QString& error, ZipMediaMember* member = nullptr);
    std::function<void(const QString&, const ZipMediaMember&)> mediaOpened;

private:
    // Choose a UEF, CSW, or ZIP archive and load the selected cassette.
    void ChooseFile();
    // Prompt for the destination of the current tape recording.
    bool ChooseSave();
    // Create or show the cassette transport controls and tape map.
    void ShowControls();
    // Update transport buttons and labels for the current cassette state.
    void UpdateTransport();

    QWidget& parent;
    QString lastFolder;
    std::unique_ptr<QTemporaryDir> zipTape;
    std::unique_ptr<QDialog> dialog;
    QAction* rewindAction = nullptr;
    QAction* unlockAction = nullptr;
    QActionGroup* speeds = nullptr;
    QListWidget* map = nullptr;
    QLabel* filename = nullptr;
    QLabel* state = nullptr;
    QCheckBox* unlock = nullptr;
    QPushButton* record = nullptr;
    QPushButton* play = nullptr;
    QPushButton* rewind = nullptr;
    QPushButton* stop = nullptr;
    QPushButton* eject = nullptr;
};
