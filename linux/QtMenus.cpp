// SPDX-License-Identifier: GPL-2.0-or-later
// Builds the Qt menus from the upstream resource and applies the frontend's menu additions
// and omissions.

#include "QtMenus.h"
#include <QMenu>
#include <QMenuBar>
#include <QStringList>
#include <string_view>
#include <vector>

namespace {
struct MenuEntry {
    enum Kind { Popup, Command, Separator, End } kind;
    const char* label;
    const char* id;
};

constexpr MenuEntry entries[] = {
#include "BeebEmMenu.inc"
};
}

// Build the shared menu hierarchy from the generated BeebEm resource entries.
QtMenus::QtMenus(QMenuBar& bar)
{
    std::vector<QMenu*> stack;
    int omittedDepth = 0;
    for (const auto& entry : entries) {
        if (omittedDepth != 0) {
            if (entry.kind == MenuEntry::Popup) ++omittedDepth;
            else if (entry.kind == MenuEntry::End) --omittedDepth;
            continue;
        }
        if (entry.kind == MenuEntry::Popup) {
            const std::string_view label(entry.label);
            if (label == "&Display Renderer" || label == "DirectX Full Screen Modes" ||
                label == "Sound Streamer") {
                omittedDepth = 1;
                continue;
            }
        }
        switch (entry.kind) {
        case MenuEntry::Popup: {
            const auto label = QString::fromLatin1(entry.label);
            stack.push_back(stack.empty() ? bar.addMenu(label) : stack.back()->addMenu(label));
            break;
        }
        case MenuEntry::End:
            stack.pop_back();
            break;
        case MenuEntry::Separator: {
            // Keep the disc and tape open commands together in the File menu.
            const auto actions = stack.back()->actions();
            if (stack.size() == 1 && !actions.isEmpty()) {
                const auto preceding = actions.back()->objectName();
                if (preceding == QStringLiteral("IDM_RUNDISC") ||
                    preceding == QStringLiteral("IDM_LOADDISC1"))
                    break;
            }
            stack.back()->addSeparator();
            break;
        }
        case MenuEntry::Command: {
            const std::string_view id(entry.id);
            if (id == "IDM_PRINTER_LPT1" || id == "IDM_PRINTER_LPT2" ||
                id == "IDM_PRINTER_LPT3" || id == "IDM_PRINTER_LPT4") {
                break;
            }
            if (id == "IDM_FILE_RESET") {
                auto* import = stack.back()->addMenu(QObject::tr("&Import"));
                const auto add = [&](const QString& label, const char* name) {
                    auto* item = import->addAction(label);
                    item->setObjectName(QString::fromLatin1(name));
                    commands.insert(name, item);
                };
                add(QObject::tr("ROM image…"), "IDM_MINT_IMPORT_ROM");
                add(QObject::tr("Disc image…"), "IDM_MINT_IMPORT_DISC");
                add(QObject::tr("Tape image…"), "IDM_MINT_IMPORT_TAPE");
                add(QObject::tr("Import BeebEm Folder…"), "IDM_MINT_IMPORT_BEEBEM");
                import->addSeparator();
                add(QObject::tr("Show media folders…"), "IDM_MINT_SHOW_MEDIA_FOLDERS");
                stack.back()->addSeparator();
            }
            const auto label = id == "IDM_RUNDISC"
                ? QObject::tr("&Run Disc... (Shift Boot)")
                : id == "IDM_VIEWREADME" ? QObject::tr("View &BeebEm website")
                : QString::fromLatin1(entry.label);
            auto* action = stack.back()->addAction(label);
            action->setObjectName(QString::fromLatin1(entry.id));
            action->setEnabled(false);
            action->setToolTip(QObject::tr("This command is awaiting a Linux port"));
            commands.insert(entry.id, action);
            if (action->objectName() == QStringLiteral("IDM_MAPFUNCS")) {
                auto* swap = stack.back()->addAction(QObject::tr("Swap Apostrophe (') and Colon (:)"));
                swap->setObjectName(QStringLiteral("IDM_SWAP_APOSTROPHE_COLON"));
                commands.insert("IDM_SWAP_APOSTROPHE_COLON", swap);
            } else if (action->objectName() == QStringLiteral("IDM_EDIT_PASTE")) {
                auto* paste = stack.back()->addAction(QObject::tr("Right-click paste"));
                paste->setObjectName(QStringLiteral("IDM_RIGHT_CLICK_PASTE"));
                commands.insert("IDM_RIGHT_CLICK_PASTE", paste);
                auto* confirm = stack.back()->addAction(QObject::tr("Right-click paste confirm"));
                confirm->setObjectName(QStringLiteral("IDM_RIGHT_CLICK_PASTE_CONFIRM"));
                commands.insert("IDM_RIGHT_CLICK_PASTE_CONFIRM", confirm);
            } else if (action->objectName() == QStringLiteral("IDM_ROMCONFIG")) {
                auto* reset = stack.back()->addAction(QObject::tr("Hard reset on ROM change"));
                reset->setObjectName(QStringLiteral("IDM_HARD_RESET_ON_ROM_CHANGE"));
                commands.insert("IDM_HARD_RESET_ON_ROM_CHANGE", reset);
            } else if (action->objectName() == QStringLiteral("IDM_SOLIDISK_SWRAM_BOARD")) {
                auto* jim = stack.back()->addMenu(QObject::tr("JIM paged RAM card"));
                for (const auto& option : {
                    MenuEntry{MenuEntry::Command, "64KB  (paging register FCFF)", "IDM_JIM_RAM64K"},
                    MenuEntry{MenuEntry::Command, "16MB (paging registers FCFE - FCFF)", "IDM_JIM_RAM16M"},
                    MenuEntry{MenuEntry::Command, "4GB (paging registers FCFD - FCFF)", "IDM_JIM_RAM4G"}}) {
                    auto* choice = jim->addAction(QObject::tr(option.label));
                    choice->setObjectName(QString::fromLatin1(option.id));
                    commands.insert(option.id, choice);
                }
            } else if (action->objectName() == QStringLiteral("IDM_EDIT_COPY")) {
                auto* copy = stack.back()->addAction(QObject::tr("Left-click-drag copy"));
                copy->setObjectName(QStringLiteral("IDM_DRAG_COPY"));
                commands.insert("IDM_DRAG_COPY", copy);
                auto* confirm = stack.back()->addAction(QObject::tr("Left-click-drag copy confirm"));
                confirm->setObjectName(QStringLiteral("IDM_DRAG_COPY_CONFIRM"));
                commands.insert("IDM_DRAG_COPY_CONFIRM", confirm);
            } else if (action->objectName() == QStringLiteral("IDM_QUICKSAVE")) {
                auto* browser = stack.back()->addAction(QObject::tr("Browse Save States…"));
                browser->setObjectName(QStringLiteral("IDM_MINT_STATE_BROWSER"));
                commands.insert("IDM_MINT_STATE_BROWSER", browser);
            } else if (action->objectName() == QStringLiteral("IDM_LOADTAPE")) {
                auto* recent = stack.back()->addMenu(QObject::tr("Recent Media"));
                recent->menuAction()->setObjectName(QStringLiteral("IDM_MINT_RECENT_MEDIA"));
                commands.insert("IDM_MINT_RECENT_MEDIA", recent->menuAction());
            } else if (action->objectName() == QStringLiteral("IDM_SELECT_HARD_DRIVE_FOLDER")) {
                auto* importImages = stack.back()->addAction(QObject::tr("Import Hard Drive Images…"));
                importImages->setObjectName(QStringLiteral("IDM_IMPORT_HARD_DRIVE_IMAGES"));
                commands.insert("IDM_IMPORT_HARD_DRIVE_IMAGES", importImages);
            } else if (action->objectName() == QStringLiteral("IDM_VIEWREADME")) {
                auto* commandLine = stack.back()->addAction(QObject::tr("Co&mmand line options"));
                commandLine->setObjectName(QStringLiteral("IDM_MINT_COMMAND_LINE"));
                commands.insert("IDM_MINT_COMMAND_LINE", commandLine);
                auto* changes = stack.back()->addAction(QObject::tr("&Changes"));
                changes->setObjectName(QStringLiteral("IDM_MINT_CHANGES"));
                commands.insert("IDM_MINT_CHANGES", changes);
                auto* acknowledgements = stack.back()->addAction(QObject::tr("Ac&knowledgements"));
                acknowledgements->setObjectName(QStringLiteral("IDM_MINT_ACKNOWLEDGEMENTS"));
                commands.insert("IDM_MINT_ACKNOWLEDGEMENTS", acknowledgements);
                auto* diagnostics = stack.back()->addAction(QObject::tr("Copy Diagnostics"));
                diagnostics->setObjectName(QStringLiteral("IDM_MINT_COPY_DIAGNOSTICS"));
                commands.insert("IDM_MINT_COPY_DIAGNOSTICS", diagnostics);
            } else if (action->objectName() == QStringLiteral("IDM_TEXTTOSPEECH_DECREASE_RATE")) {
                stack.back()->addSeparator();
                for (const auto& command : {MenuEntry{MenuEntry::Command, "Read Screen", "IDM_TTS_READ_SCREEN"},
                                            MenuEntry{MenuEntry::Command, "Stop Speaking", "IDM_TTS_STOP"}}) {
                    auto* speech = stack.back()->addAction(QObject::tr(command.label));
                    speech->setObjectName(QString::fromLatin1(command.id));
                    commands.insert(command.id, speech);
                }
            }
            break;
        }
        }
    }
}

// Find the Qt action associated with an upstream command ID.
QAction* QtMenus::Action(const char* id) const
{
    auto* action = commands.value(id);
    if (!action) qFatal("BeebEm menu command %s is missing from IDR_MENU", id);
    action->setEnabled(true);
    action->setToolTip({});
    return action;
}

// Check that the menu structure contains the expected commands.
bool QtMenus::Verify(const QMenuBar& bar)
{
    QStringList labels;
    for (const auto* action : bar.actions()) {
        auto label = action->text();
        labels.append(label.remove('&'));
    }
    return labels == QStringList{"File", "Edit", "Comms", "View", "Speed",
                                 "Sound", "AMX", "Hardware", "Options", "Help"};
}
