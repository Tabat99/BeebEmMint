// SPDX-License-Identifier: GPL-2.0-or-later
// Loads BeebEm keyboard maps, translates Qt events, and tracks multiple held keys and
// modifier state.

#include "QtKeyboard.h"
#include "QtMenus.h"

#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QMessageBox>
#include <QSaveFile>
#include <QSettings>
#include <QTextStream>
#include <algorithm>
#include <linux/input-event-codes.h>
#include <sstream>
#include <utility>

#include "6502core.h"
#include "Master512CoPro.h"
#include "ArmTube.h"
#include "Tube.h"
#include "Rtc.h"
#include "Machine.h"
#include "Scsi.h"
#include "Ide.h"
#include "Sound.h"
#include "Speech.h"
#include "SysVia.h"

namespace {
constexpr auto mapHeader = "*** BeebEm Keymap ***";
struct HostKey { unsigned code; int vk; const char* name; };
constexpr HostKey hostKeys[] = {
    {KEY_A, 65, "A"},
    {KEY_B, 66, "B"},
    {KEY_C, 67, "C"},
    {KEY_D, 68, "D"},
    {KEY_E, 69, "E"},
    {KEY_F, 70, "F"},
    {KEY_G, 71, "G"},
    {KEY_H, 72, "H"},
    {KEY_I, 73, "I"},
    {KEY_J, 74, "J"},
    {KEY_K, 75, "K"},
    {KEY_L, 76, "L"},
    {KEY_M, 77, "M"},
    {KEY_N, 78, "N"},
    {KEY_O, 79, "O"},
    {KEY_P, 80, "P"},
    {KEY_Q, 81, "Q"},
    {KEY_R, 82, "R"},
    {KEY_S, 83, "S"},
    {KEY_T, 84, "T"},
    {KEY_U, 85, "U"},
    {KEY_V, 86, "V"},
    {KEY_W, 87, "W"},
    {KEY_X, 88, "X"},
    {KEY_Y, 89, "Y"},
    {KEY_Z, 90, "Z"},
    {KEY_0, 48, "0"},
    {KEY_1, 49, "1"},
    {KEY_2, 50, "2"},
    {KEY_3, 51, "3"},
    {KEY_4, 52, "4"},
    {KEY_5, 53, "5"},
    {KEY_6, 54, "6"},
    {KEY_7, 55, "7"},
    {KEY_8, 56, "8"},
    {KEY_9, 57, "9"},
    {KEY_F1, 112, "F1"},
    {KEY_F2, 113, "F2"},
    {KEY_F3, 114, "F3"},
    {KEY_F4, 115, "F4"},
    {KEY_F5, 116, "F5"},
    {KEY_F6, 117, "F6"},
    {KEY_F7, 118, "F7"},
    {KEY_F8, 119, "F8"},
    {KEY_F9, 120, "F9"},
    {KEY_F10, 121, "F10"},
    {KEY_F11, 122, "F11"},
    {KEY_F12, 123, "F12"},
    {KEY_BACKSPACE, 8, "Backspace"},
    {KEY_TAB, 9, "Tab"},
    {KEY_ENTER, 13, "Enter"},
    {KEY_LEFTSHIFT, 16, "Shift"},
    {KEY_RIGHTSHIFT, 16, "Right Shift"},
    {KEY_LEFTCTRL, 17, "Ctrl"},
    {KEY_RIGHTCTRL, 17, "Right Ctrl"},
    {KEY_LEFTALT, 18, "Alt"},
    {KEY_RIGHTALT, 18, "Right Alt"},
    {KEY_PAUSE, 19, "Pause / Break"},
    {KEY_CAPSLOCK, 20, "Caps Lock"},
    {KEY_ESC, 27, "Escape"},
    {KEY_SPACE, 32, "Space"},
    {KEY_PAGEUP, 33, "Page Up"},
    {KEY_PAGEDOWN, 34, "Page Down"},
    {KEY_END, 35, "End"},
    {KEY_HOME, 36, "Home"},
    {KEY_LEFT, 37, "Left"},
    {KEY_UP, 38, "Up"},
    {KEY_RIGHT, 39, "Right"},
    {KEY_DOWN, 40, "Down"},
    {KEY_INSERT, 45, "Insert"},
    {KEY_DELETE, 46, "Delete"},
    {KEY_LEFTMETA, 91, "Super"},
    {KEY_RIGHTMETA, 92, "Right Super"},
    {KEY_SEMICOLON, 186, "Semicolon"},
    {KEY_EQUAL, 187, "Equals"},
    {KEY_COMMA, 188, "Comma"},
    {KEY_MINUS, 189, "Minus"},
    {KEY_DOT, 190, "Period"},
    {KEY_SLASH, 191, "Slash"},
    {KEY_GRAVE, 192, "Grave"},
    {KEY_LEFTBRACE, 219, "Left bracket"},
    {KEY_BACKSLASH, 220, "Backslash"},
    {KEY_RIGHTBRACE, 221, "Right bracket"},
    {KEY_APOSTROPHE, 222, "Apostrophe"},
    {KEY_102ND, 226, "ISO extra key"},
    {KEY_KPASTERISK, 106, "Keypad *"},
    {KEY_KPPLUS, 107, "Keypad +"},
    {KEY_KPMINUS, 109, "Keypad -"},
    {KEY_KPDOT, 110, "Keypad decimal"},
    {KEY_KPSLASH, 111, "Keypad /"},
    {KEY_KPENTER, 13, "Keypad Enter"},
    {KEY_KP0, 96, "Keypad 0"},
    {KEY_KP1, 97, "Keypad 1"},
    {KEY_KP2, 98, "Keypad 2"},
    {KEY_KP3, 99, "Keypad 3"},
    {KEY_KP4, 100, "Keypad 4"},
    {KEY_KP5, 101, "Keypad 5"},
    {KEY_KP6, 102, "Keypad 6"},
    {KEY_KP7, 103, "Keypad 7"},
    {KEY_KP8, 104, "Keypad 8"},
    {KEY_KP9, 105, "Keypad 9"},
};

struct SymbolKeys { int vk; char plain; char shifted; };
constexpr SymbolKeys symbols[] = {
    {'1', '1', '!'}, {'2', '2', '@'}, {'3', '3', '#'}, {'4', '4', '$'},
    {'5', '5', '%'}, {'6', '6', '^'}, {'7', '7', '&'}, {'8', '8', '*'},
    {'9', '9', '('}, {'0', '0', ')'}, {186, ';', ':'}, {187, '=', '+'},
    {188, ',', '<'}, {189, '-', '_'}, {190, '.', '>'}, {191, '/', '?'},
    {192, '`', '~'}, {219, '[', '{'}, {220, '\\', '|'}, {221, ']', '}'},
    {222, '\'', '"'},
};
}

// Load the default and user key maps and apply the launch-time swap.
QtKeyboard::QtKeyboard(const QString& directory, bool preferences, KeySwap launchSwap)
    : launchSwap(launchSwap)
{
    if (!ReadMap(directory + "/Default.kmap", positional) ||
        !ReadMap(directory + "/USLogical.kmap", logical) ||
        !ReadMap(directory + "/DefaultUser.kmap", user))
        qFatal("Cannot load the bundled BeebEm keyboard maps");

    if (!preferences) return;
    const QSettings settings("BeebEmMint", "BeebEmMint");
    const int saved = settings.value("keyboard/mode", Logical).toInt();
    if (saved >= Default && saved <= User) mode = static_cast<Mode>(saved);
    userPath = settings.value("keyboard/userFile").toString();
    if (!userPath.isEmpty() && !ReadMap(userPath, user)) userPath.clear();
    mapAS = settings.value("keyboard/mapAS").toBool();
    mapFunctions = settings.value("keyboard/mapFunctions").toBool();
    swapApostropheColon = settings.value("keyboard/swapApostropheColon").toBool();
    disableMeta = settings.value("keyboard/disableMeta").toBool();
    disableBreak = settings.value("keyboard/disableBreak").toBool();
    disableEscape = settings.value("keyboard/disableEscape").toBool();
    disableShortcuts = settings.value("keyboard/disableShortcuts").toBool();
}

// Verify that the expected default keyboard map files can be read.
bool QtKeyboard::CanLoadDefaultMaps(const QString& directory)
{
    KeyMap candidate{};
    return ReadMap(directory + "/Default.kmap", candidate) &&
           ReadMap(directory + "/USLogical.kmap", candidate) &&
           ReadMap(directory + "/DefaultUser.kmap", candidate);
}

// Read a BeebEm keyboard map into the supplied binding table.
bool QtKeyboard::ReadMap(const QString& path, KeyMap& destination)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text) || file.size() > 65536) return false;
    QTextStream stream(&file);
    if (stream.readLine() != mapHeader || !stream.readLine().trimmed().isEmpty()) return false;
    KeyMap parsed{};
    for (auto& entry : parsed) {
        const auto line = stream.readLine();
        std::istringstream fields(line.section('#', 0, 0).toStdString());
        for (auto& binding : entry) {
            int shift = 0;
            if (!(fields >> binding.row >> binding.column >> shift) || shift < 0 || shift > 1)
                return false;
            const int row = binding.row;
            const int col = binding.column;
            if (!((row >= 0 && row < 8 && col >= 0 && col < 16) ||
                  (row == -2 && col == -2) || (row == -3 && (col == -3 || col == -4)) ||
                  row == -9 || row == -10))
                return false;
            binding.shift = shift != 0;
        }
    }
    destination = parsed;
    return true;
}

// Save the supplied binding table in BeebEm keyboard map format.
bool QtKeyboard::WriteMap(const QString& path, const KeyMap& source)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return false;
    QTextStream stream(&file);
    stream << mapHeader << "\n\n";
    for (const auto& entry : source) {
        for (const auto& binding : entry)
            stream << binding.row << ' ' << binding.column << ' ' << int(binding.shift) << ' ';
        stream << '\n';
    }
    stream.flush();
    return stream.status() == QTextStream::Ok && file.commit();
}

// Convert a Qt key event into the key identifier used by the map files.
int QtKeyboard::VirtualKey(const QKeyEvent& event)
{
    // Both Qt desktop backends report XKB keycodes (Linux input code plus eight).
    for (const auto& key : hostKeys) {
        if (event.nativeScanCode() == key.code + 8) return key.vk;
    }
    return 0;
}

// Release held guest keys and reset the tracked host bindings.
void QtKeyboard::Release()
{
    held.clear();
    BeebReleaseAllKeys();
}

// Release held keys before switching to another key map.
void QtKeyboard::SetMode(Mode next)
{
    Release();
    mode = next;
}

// Find the BBC key and modifier combination for a printable character.
QtKeyboard::Binding QtKeyboard::LogicalCharacter(char symbol) const
{
    if (symbol >= 'a' && symbol <= 'z') return logical[symbol - 'a' + 'A'][0];
    if (symbol >= 'A' && symbol <= 'Z') return logical[symbol][1];
    if (symbol == ' ') return logical[' '][0];
    for (const auto& keys : symbols) {
        if (symbol == keys.plain) return logical[keys.vk][0];
        if (symbol == keys.shifted) return logical[keys.vk][1];
    }
    return {};
}

// The guest has one Shift state. Recompute it whenever the held-key list changes.
void QtKeyboard::SyncShift() const
{
    const auto last = std::find_if(held.rbegin(), held.rend(), [](const Held& key) {
        return key.binding.row > 0 || (key.binding.row == 0 && key.binding.column > 1);
    });
    const bool physical = std::any_of(held.begin(), held.end(), [](const Held& key) {
        return key.binding.row == 0 && key.binding.column == 0;
    });
    const bool shift = last != held.rend() && last->forceShift
        ? last->binding.shift : physical;
    (shift ? BeebKeyDown : BeebKeyUp)(0, 0);
}

// Apply a host key press or release to the guest keyboard matrix.
bool QtKeyboard::Handle(const QKeyEvent& event, bool down)
{
    const int vk = VirtualKey(event);
    if (vk == 0) return false;
    if ((vk == 91 || vk == 92) && !disableMeta) return false;
    if (event.isAutoRepeat()) return true;
    const unsigned scan = event.nativeScanCode();
    const auto previous = std::find_if(held.begin(), held.end(), [scan](const Held& key) {
        return key.scan == scan;
    });
    if (!down) {
        if (previous == held.end()) return true;
        // Release the original guest binding even if the host modifiers have since changed.
        const auto binding = previous->binding;
        held.erase(previous);
        const bool stillHeld = std::any_of(held.begin(), held.end(), [&](const Held& key) {
            return key.binding.row == binding.row && key.binding.column == binding.column;
        });
        if (binding.row >= 0 && !stillHeld) BeebKeyUp(binding.row, binding.column);
        SyncShift();
        if (binding.row == -2 && !disableBreak) {
            if (SpeechStarted) SpeechStart();
            Init6502Core();
            if (TubeType == TubeDevice::Acorn65C02) {
                // Restart the parasite and clear the Tube link along with the host.
                Init65C02Core();
            } else if (TubeType == TubeDevice::Master512CoPro) {
                RTCSetBootFilingSystem(-1);
                R1Status = 0;
                ResetTube();
                master512CoPro.Reset();
            } else if (TubeType == TubeDevice::AcornArm || TubeType == TubeDevice::SprowArm) {
                ResetArmTube(false);
            }
            SCSIReset();
            IDEReset();
            ResetFloppyController();
        }
        if (binding.row == -3 && !disableShortcuts)
            SoundTuning += binding.column == -3 ? 0.1 : -0.1;
        return true;
    }
    if (previous != held.end()) return true;

    const bool shift = event.modifiers().testFlag(Qt::ShiftModifier);
    const KeyMap& map = mode == User ? user : mode == Default ? positional : logical;
    Binding binding = map[vk][shift];
    if (mode == Logical && !event.modifiers().testFlag(Qt::KeypadModifier)) {
        if (event.key() >= Qt::Key_A && event.key() <= Qt::Key_Z) {
            binding = map[event.key()][shift];
        } else if (event.text().size() == 1) {
            const auto symbol = event.text().front();
            if (symbol == QChar(0x00a3)) binding = {2, 8, true};
            for (const auto& keys : symbols) {
                if (symbol == QLatin1Char(keys.plain)) {
                    binding = map[keys.vk][0];
                    break;
                }
                if (symbol == QLatin1Char(keys.shifted)) {
                    binding = map[keys.vk][1];
                    break;
                }
            }
        }
    }
    if (mapAS && (vk == 'A' || vk == 'S'))
        binding = vk == 'A' ? Binding{4, 0, shift} : Binding{0, 1, shift};
    if (mapFunctions && vk >= 112 && vk <= 121) {
        const auto function = vk == 112 ? Binding{2, 0, false} : map[vk - 1][0];
        binding.row = function.row;
        binding.column = function.column;
    }
    const auto& unshifted = map[vk][0];
    const auto& shifted = map[vk][1];
    // When both PC variants use the same BBC key and the corresponding
    // Shift state, follow the live modifier even if this key went down first.
    const bool followsShift = unshifted.row == shifted.row && unshifted.column == shifted.column &&
        !unshifted.shift && shifted.shift && binding.shift == shift;
    bool forceShift = mode != Default && !followsShift;
    const auto text = event.text();
    if (text.size() == 1 && !event.modifiers().testFlag(Qt::KeypadModifier)) {
        const unsigned symbol = text.front().unicode();
        const char target = launchSwap.first ? launchSwap.Target(symbol)
            : swapApostropheColon ? ApostropheColonSwap.Target(symbol) : 0;
        if (target) {
            binding = LogicalCharacter(target);
            forceShift = true;
        }
    }
    if ((disableEscape && binding.row == 7 && binding.column == 0) ||
        ((vk == 91 || vk == 92) && disableMeta) || binding.row <= -9)
        return true;

    held.push_back({scan, binding, forceShift});
    SyncShift();
    if (binding.row >= 0 && (binding.row != 0 || binding.column != 0))
        BeebKeyDown(binding.row, binding.column);
    return true;
}

// Store the current keyboard mode and mapping options.
void QtKeyboard::SavePreferences(QSettings& settings) const
{
    settings.setValue("keyboard/mode", static_cast<int>(mode));
    settings.setValue("keyboard/userFile", userPath);
    settings.setValue("keyboard/mapAS", mapAS);
    settings.setValue("keyboard/mapFunctions", mapFunctions);
    settings.setValue("keyboard/swapApostropheColon", swapApostropheColon);
    settings.setValue("keyboard/disableMeta", disableMeta);
    settings.setValue("keyboard/disableBreak", disableBreak);
    settings.setValue("keyboard/disableEscape", disableEscape);
    settings.setValue("keyboard/disableShortcuts", disableShortcuts);
}

// Open the key-map editor and save accepted changes.
void QtKeyboard::Edit(QWidget* parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Define User Key Mapping"));
    auto* layout = new QFormLayout(&dialog);
    auto* host = new QComboBox(&dialog);
    for (const auto& key : hostKeys) host->addItem(QString::fromLatin1(key.name), key.vk);
    auto* hostShift = new QCheckBox(QObject::tr("Shift held"), &dialog);
    auto* target = new QComboBox(&dialog);
    auto* bbcShift = new QCheckBox(QObject::tr("Shift held"), &dialog);
    target->addItem(QObject::tr("Unassigned"), -9);
    target->addItem(QObject::tr("BREAK"), -2);
    target->addItem(QObject::tr("Raise tone"), -3);
    target->addItem(QObject::tr("Lower tone"), -4);
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 16; ++column) {
            QStringList names;
            for (const auto& key : hostKeys) {
                const auto binding = positional[key.vk][0];
                const auto name = QString::fromLatin1(key.name);
                if (binding.row == row && binding.column == column && !names.contains(name))
                    names.append(name);
            }
            QString label = names.value(0);
            if (row == 4 && column == 8) label = QStringLiteral(": / *");
            if (row == 4 && column == 7) label = QStringLiteral("@");
            if (row == 2 && column == 0) label = QStringLiteral("f0");
            if (!label.isEmpty())
                target->addItem(QObject::tr("%1 (row %2, column %3)").arg(label).arg(row).arg(column), row * 16 + column);
        }
    }
    layout->addRow(QObject::tr("PC key"), host);
    layout->addRow(QObject::tr("PC modifier"), hostShift);
    layout->addRow(QObject::tr("BBC key"), target);
    layout->addRow(QObject::tr("BBC modifier"), bbcShift);
    auto select = [&] {
        const auto binding = user[host->currentData().toInt()][hostShift->isChecked()];
        const int value = binding.row >= 0 ? binding.row * 16 + binding.column
            : binding.row == -3 ? binding.column : binding.row;
        const int index = target->findData(value);
        target->setCurrentIndex(index >= 0 ? index : 0);
        bbcShift->setChecked(binding.shift);
    };
    QObject::connect(host, &QComboBox::currentIndexChanged, &dialog, select);
    QObject::connect(hostShift, &QCheckBox::toggled, &dialog, select);
    select();
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted) return;
    const int value = target->currentData().toInt();
    user[host->currentData().toInt()][hostShift->isChecked()] = {
        value >= 0 ? value / 16 : value == -4 ? -3 : value,
        value >= 0 ? value % 16 : value == -9 ? 0 : value,
        bbcShift->isChecked()
    };
    Release();
}

// Connect the keyboard layout and mapping actions to their handlers.
void QtKeyboard::BindMenu(QtMenus& menus, QWidget* parent)
{
    QObject::connect(menus.Action("IDM_DEFINEKEYMAP"), &QAction::triggered, parent,
                     [this, parent] { Edit(parent); });
    QObject::connect(menus.Action("IDM_LOADKEYMAP"), &QAction::triggered, parent,
                     [this, parent] {
        const auto path = QFileDialog::getOpenFileName(parent, QObject::tr("Load User Key Mapping"), userPath,
                                                       QObject::tr("BeebEm key maps (*.kmap)"));
        if (path.isEmpty()) return;
        if (ReadMap(path, user)) {
            userPath = path;
            Release();
        } else {
            QMessageBox::warning(parent, QObject::tr("Invalid key map"), QObject::tr("Could not read %1").arg(path));
        }
    });
    QObject::connect(menus.Action("IDM_SAVEKEYMAP"), &QAction::triggered, parent,
                     [this, parent] {
        QFileDialog dialog(parent, QObject::tr("Save User Key Mapping"), userPath,
                           QObject::tr("BeebEm key maps (*.kmap)"));
        dialog.setAcceptMode(QFileDialog::AcceptSave);
        dialog.setDefaultSuffix("kmap");
        if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty()) return;
        const auto path = dialog.selectedFiles().front();
        if (WriteMap(path, user)) userPath = path;
        else QMessageBox::warning(parent, QObject::tr("Save failed"), QObject::tr("Could not write %1").arg(path));
    });
    auto* group = new QActionGroup(parent);
    auto addMode = [&](const char* id, Mode value) {
        auto* action = group->addAction(menus.Action(id));
        action->setCheckable(true);
        action->setChecked(mode == value);
        QObject::connect(action, &QAction::triggered, parent, [this, value] { SetMode(value); });
    };
    addMode("IDM_USERKYBDMAPPING", User);
    addMode("IDM_DEFAULTKYBDMAPPING", Default);
    addMode("IDM_LOGICALKYBDMAPPING", Logical);

    auto toggle = [&](const char* id, bool& field) {
        auto* action = menus.Action(id);
        action->setCheckable(true);
        action->setChecked(field);
        QObject::connect(action, &QAction::toggled, parent, [this, &field](bool checked) {
            Release();
            field = checked;
        });
        return action;
    };
    toggle("IDM_MAPAS", mapAS);
    toggle("IDM_MAPFUNCS", mapFunctions);
    auto* swap = menus.Action("IDM_SWAP_APOSTROPHE_COLON");
    swap->setCheckable(true);
    swap->setChecked(launchSwap.first ? launchSwap.Target('\'') == ':' : swapApostropheColon);
    QObject::connect(swap, &QAction::toggled, parent, [this](bool checked) {
        Release();
        launchSwap = {};
        swapApostropheColon = checked;
    });
    const auto actions = std::array{
        toggle("IDM_DISABLEKEYSWINDOWS", disableMeta),
        toggle("IDM_DISABLEKEYSBREAK", disableBreak),
        toggle("IDM_DISABLEKEYSESCAPE", disableEscape),
        toggle("IDM_DISABLEKEYSSHORTCUT", disableShortcuts),
    };
    QObject::connect(menus.Action("IDM_DISABLEKEYSALL"), &QAction::triggered, parent,
                     [actions] {
        const bool all = std::all_of(actions.begin(), actions.end(), [](const QAction* action) {
            return action->isChecked();
        });
        for (auto* action : actions) action->setChecked(!all);
    });
}

// Check that the keyboard map files can be read and written in the test directory.
bool QtKeyboard::VerifyMaps(const QString& testDirectory)
{
    const auto path = testDirectory + "/roundtrip.kmap";
    KeyMap copy{};
    if (!WriteMap(path, user) || !ReadMap(path, copy)) return false;
    for (std::size_t key = 0; key < user.size(); ++key) {
        for (std::size_t shift = 0; shift < 2; ++shift) {
            const auto a = user[key][shift];
            const auto b = copy[key][shift];
            if (a.row != b.row || a.column != b.column || a.shift != b.shift) return false;
        }
    }
    return true;
}
