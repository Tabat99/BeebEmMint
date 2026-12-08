// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the menu builder and lookup by upstream BeebEm command ID.

#pragma once
#include <QAction>
#include <QHash>

class QMenuBar;

// Exposes actions by upstream command ID so the frontend can attach Linux handlers.
class QtMenus {
public:
    // Build the Qt actions and menu hierarchy from BeebEm resource IDs.
    explicit QtMenus(QMenuBar& bar);
    // Find the Qt action associated with an upstream command ID.
    QAction* Action(const char* id) const;
    // Check that the menu structure contains the expected commands.
    static bool Verify(const QMenuBar& bar);

private:
    QHash<QByteArray, QAction*> commands;
};
