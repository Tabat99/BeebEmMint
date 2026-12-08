// SPDX-License-Identifier: GPL-2.0-or-later
// Defines the Qt keyboard controller, map types, and held-key state.

#pragma once
#include "KeySwap.h"
#include <QString>
#include <array>
#include <vector>

class QKeyEvent;
class QSettings;
class QtMenus;
class QWidget;

// Manages the Qt key maps and remembers the guest binding of each held host key.
class QtKeyboard {
public:
    // Load the default and user key maps and apply the launch-time swap.
    QtKeyboard(const QString& directory, bool preferences, KeySwap launchSwap);
    // Verify that the expected default keyboard map files can be read.
    static bool CanLoadDefaultMaps(const QString& directory);
    // Connect the keyboard layout and mapping actions to their handlers.
    void BindMenu(QtMenus& menus, QWidget* parent);
    // Apply a host key press or release to the guest keyboard matrix.
    bool Handle(const QKeyEvent& event, bool down);
    // Release held guest keys and reset the tracked host bindings.
    void Release();
    // Store the current keyboard mode and mapping options.
    void SavePreferences(QSettings& settings) const;
    // Check that the keyboard map files can be read and written in the test directory.
    bool VerifyMaps(const QString& testDirectory);

private:
    struct Binding { int row = -9; int column = 0; bool shift = false; };
    using KeyMap = std::array<std::array<Binding, 2>, 256>;
    enum Mode { Default, Logical, User };
    struct Held { unsigned scan; Binding binding; bool forceShift; };

    // Read a BeebEm keyboard map into the supplied binding table.
    static bool ReadMap(const QString& path, KeyMap& destination);
    // Save the supplied binding table in BeebEm keyboard map format.
    static bool WriteMap(const QString& path, const KeyMap& source);
    // Convert a Qt key event into the key identifier used by the map files.
    static int VirtualKey(const QKeyEvent& event);
    // Find the BBC key and modifier combination for a printable character.
    Binding LogicalCharacter(char symbol) const;
    // Recompute the guest Shift state from the keys currently held.
    void SyncShift() const;
    // Release held keys before switching to another key map.
    void SetMode(Mode mode);
    // Open the key-map editor and save accepted changes.
    void Edit(QWidget* parent);

    KeyMap positional{};
    KeyMap logical{};
    KeyMap user{};
    QString userPath;
    Mode mode = Logical;
    bool mapAS = false;
    bool mapFunctions = false;
    bool swapApostropheColon = false;
    KeySwap launchSwap;
    bool disableMeta = false;
    bool disableBreak = false;
    bool disableEscape = false;
    bool disableShortcuts = false;
    std::vector<Held> held;
};
