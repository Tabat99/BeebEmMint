// SPDX-License-Identifier: GPL-2.0-or-later
// Runs the main Qt frontend and connects the emulator core to display, input, menus,
// devices, and dialogs.
// Display owns frame presentation and pointer input. Window owns the emulation timer,
// command handlers, and dialogs. The entry point resolves launch options and ROMs.

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHelpEvent>
#include <QHoverEvent>
#include <QIcon>
#include <QImage>
#include <QImageWriter>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QSaveFile>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QSysInfo>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QTextCursor>
#include <QTimer>
#include <QToolTip>
#include <QThread>
#include <QEventLoop>
#include <QProgressDialog>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>
#include <QtEndian>
#include <SDL3/SDL.h>
#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <limits>
#include <linux/input-event-codes.h>
#include <map>
#include <memory>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

#include "Host.h"
#include "6502core.h"
#include "ArmTube.h"
#include "AtoDConv.h"
#include "BeebMem.h"
#include "Debug.h"
#include "DebuggerStep.h"
#include "Disasm6502.h"
#include "Disc1770.h"
#include "Disc8271.h"
#include "DiscBootDisplay.h"
#include "DiscInfo.h"
#include "Econet.h"
#include "Ide.h"
#include "LaunchOptions.h"
#include "Machine.h"
#include "Master512CoPro.h"
#include "MintTitleBar.h"
#include "Music5000.h"
#include "JimRam.h"
#include "Sasi.h"
#include "PALRom.h"
#include "QtDisc.h"
#include "QtKeyboard.h"
#include "QtMenus.h"
#include "QtState.h"
#include "QtTape.h"
#include "QtZipMedia.h"
#include "Rtc.h"
#include "ScreenSpeechText.h"
#include "Scsi.h"
#include "Serial.h"
#include "Sound.h"
#include "Speech.h"
#include "SysVia.h"
#include "Teletext.h"
#include "TextDragSelection.h"
#include "Tube.h"
#include "UserPortRTC.h"
#include "UserVia.h"
#include "Z80mem.h"
#include "Z80.h"
#include <QDir>
#include <QDirIterator>
#include <QSettings>
#include <QSignalBlocker>

namespace {
// The bundled MOS ROMs use a 32-byte wraparound keyboard buffer at &03E0–&03FF.
constexpr int keyboardStart = 0xe0;

struct KeyboardBuffer {
  Model model;
  int insertionRoutine;
  int activeVector;
  int readPointer;
  int writePointer;
  int firstHelper;
  int endHelper;
  std::array<unsigned char, 16> signature;
};

// Match the MOS keyboard routine before using model-specific buffer addresses.
const KeyboardBuffer *FindKeyboardBuffer() {
  static constexpr KeyboardBuffer buffers[] = {
      {Model::B,
       0xe4b3,
       0xe4b3,
       0x02d8,
       0x02e1,
       0xe450,
       0xe4e3,
       {0x08, 0x78, 0x48, 0xbc, 0xe1, 0x02, 0xc8, 0xd0, 0x03, 0xbc, 0x47, 0xe4,
        0x98, 0xdd, 0xd8, 0x02}},
      {Model::IntegraB,
       0xe4b3,
       0x088c,
       0x02d8,
       0x02e1,
       0xe450,
       0xe4e3,
       {0x08, 0x78, 0x48, 0xbc, 0xe1, 0x02, 0xc8, 0xd0, 0x03, 0xbc, 0x47, 0xe4,
        0x98, 0xdd, 0xd8, 0x02}},
      {Model::BPlus,
       0xdea4,
       0xdea4,
       0x02d8,
       0x02e1,
       0xde43,
       0xded4,
       {0x08, 0x78, 0x48, 0xbc, 0xe1, 0x02, 0xc8, 0xd0, 0x03, 0xbc, 0x3a, 0xde,
        0x98, 0xdd, 0xd8, 0x02}},
      {Model::Master128,
       0xea43,
       0xea43,
       0x02d7,
       0x02e0,
       0xe9e4,
       0xea73,
       {0x08, 0x78, 0x48, 0xbd, 0xe0, 0x02, 0x1a, 0xd0, 0x03, 0xbd, 0xdb, 0xe9,
        0xdd, 0xd7, 0x02, 0xf0}},
      {Model::MasterET,
       0xe8eb,
       0xe8eb,
       0x02d7,
       0x02e0,
       0xe88c,
       0xe91b,
       {0x08, 0x78, 0x48, 0xbd, 0xe0, 0x02, 0x1a, 0xd0, 0x03, 0xbd, 0x83, 0xe8,
        0xdd, 0xd7, 0x02, 0xf0}},
  };
  for (const auto &buffer : buffers) {
    if (buffer.model != MachineType)
      continue;
    const int startTable = buffer.signature[10] | (buffer.signature[11] << 8);
    if (WholeRam[startTable] == keyboardStart &&
        std::equal(buffer.signature.begin(), buffer.signature.end(),
                   WholeRam + buffer.insertionRoutine))
      return &buffer;
  }
  return nullptr;
}

enum class MediaStatus { Drives, Tape, Rom };

// Read the active filing system from MOS workspace to select the status-bar display.
MediaStatus ActiveMediaStatus() {
  // These MOS workspace locations are used by the ROMs identified above.
  if (!FindKeyboardBuffer())
    return MediaStatus::Drives;
  if (MachineType == Model::Master128 || MachineType == Model::MasterET) {
    const unsigned filingSystem =
        FSRam[0x1f00]; // MOS filing system ID at &DF00.
    if (filingSystem == 1 || filingSystem == 2)
      return MediaStatus::Tape;
    if (filingSystem == 3)
      return MediaStatus::Rom;
    return MediaStatus::Drives;
  }

  const int filingVector = WholeRam[0x21e] | (WholeRam[0x21f] << 8);
  const int tapeAndRomVector = MachineType == Model::BPlus ? 0xf19b : 0xf1b1;
  if (filingVector != tapeAndRomVector)
    return MediaStatus::Drives;
  return WholeRam[0x247] & 2 ? MediaStatus::Rom : MediaStatus::Tape;
}

// Return the recognised MOS buffer layout when the host can accept keyboard input.
const KeyboardBuffer *ActiveKeyboardBuffer() {
  const auto *buffer = FindKeyboardBuffer();
  const int vector = WholeRam[0x022a] | (WholeRam[0x022b] << 8);
  return buffer && buffer->activeVector == vector ? buffer : nullptr;
}

// Check whether the CPU is inside a MOS routine that accesses the keyboard buffer.
bool KeyboardBufferInUse(const KeyboardBuffer &buffer) {
  return (ProgramCounter >= buffer.firstHelper &&
          ProgramCounter < buffer.endHelper) ||
         (buffer.model == Model::IntegraB && ProgramCounter >= 0x088c &&
          ProgramCounter < 0x08ab);
}

// Look for a BASIC prompt before feeding startup commands.
bool HasBasicPrompt() {
  if (!TeletextEnabled)
    return false;
  for (int row = 0; row < CRTC_VerticalDisplayed; ++row) {
    char text[256]{};
    VideoGetText(text, row);
    std::string_view line(text);
    const auto first = line.find_first_not_of(' ');
    if (first != std::string_view::npos && line[first] == '>' &&
        line.find_first_not_of(' ', first + 1) == std::string_view::npos)
      return true;
  }
  return false;
}

// Append a byte to the guest ring buffer when there is space.
bool InsertKeyboardByte(const KeyboardBuffer &buffer, unsigned char value) {
  const auto read = WholeRam[buffer.readPointer];
  const auto write = WholeRam[buffer.writePointer];
  if (read < keyboardStart || write < keyboardStart)
    return false;
  const int next = write == 0xff ? keyboardStart : write + 1;
  if (next == read)
    return false;
  WholeRam[0x0300 + write] = value;
  WholeRam[buffer.writePointer] = static_cast<unsigned char>(next);
  return true;
}

// Convert host clipboard text to the byte stream accepted by the guest keyboard buffer.
QByteArray ClipboardTextForBbc(QString text, bool &skipped) {
  text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
  QByteArray bytes;
  bytes.reserve(text.size());
  for (const auto character : text) {
    const auto code = character.unicode();
    if (code == '\t')
      bytes.append("    ");
    else if (code == '\r' || code == '\n')
      bytes.append('\r');
    else if (code == 0x00a3)
      bytes.append('#');
    else if (code >= 0x20 && code <= 0x7e)
      bytes.append(static_cast<char>(code));
    else
      skipped = true;
  }
  return bytes;
}

// Use the host's libraries and plugins when an AppImage starts an external utility.
QProcessEnvironment HostProcessEnvironment() {
  auto environment = QProcessEnvironment::systemEnvironment();
  if (environment.contains(QStringLiteral("APPIMAGE"))) {
    environment.remove(QStringLiteral("LD_LIBRARY_PATH"));
    environment.remove(QStringLiteral("LD_PRELOAD"));
    environment.remove(QStringLiteral("QT_PLUGIN_PATH"));
    environment.remove(QStringLiteral("QT_QPA_PLATFORM_PLUGIN_PATH"));
  }
  return environment;
}

// Builds and AppImages place data beside the executable; DEBs install it under share.
QString RuntimeDataDirectory() {
  const QDir executable(QApplication::applicationDirPath());
  const auto local = executable.filePath(QStringLiteral("data"));
  if (QFileInfo(QDir(local).filePath(QStringLiteral("Teletext.fnt"))).isFile())
    return local;
  return QDir::cleanPath(
      executable.filePath(QStringLiteral("../share/BeebEmMint")));
}

// Locate the packaged defaults used to seed writable user data.
QString BundledUserData() {
  return QDir(RuntimeDataDirectory()).filePath(QStringLiteral("UserData"));
}

// Create the writable user-data tree and seed missing defaults on first launch.
QString SeedUserData(const QDir &source, const QDir &destination) {
  const auto from = source.canonicalPath();
  const auto to = destination.canonicalPath();
  if (to.isEmpty())
    return QObject::tr("The selected user-data folder does not exist.");
  if (!from.isEmpty() && (from == to || to.startsWith(from + QLatin1Char('/'))))
    return QObject::tr(
        "Choose a folder outside the bundled UserData directory.");

  for (const auto &folder : {"BeebFile/BBC", "BeebFile/BBCINT",
                              "BeebFile/BPLUS", "BeebFile/M128",
                              "BeebFile/Master ET", "BeebState", "DiscIms",
                              "Keyboard", "Phroms", "Tapes"}) {
    if (!destination.mkpath(QString::fromLatin1(folder)))
      return QObject::tr("Could not create %1.")
          .arg(destination.filePath(QString::fromLatin1(folder)));
  }
  if (from.isEmpty())
    return {};

  const QDir bundledRoot(from);
  QDirIterator files(from, QDir::Files | QDir::NoSymLinks,
                     QDirIterator::Subdirectories);
  while (files.hasNext()) {
    const auto bundled = files.next();
    const auto relative = bundledRoot.relativeFilePath(bundled);
    // Keep installation data separate from firmware supplied by the user.
    if (!relative.startsWith(QStringLiteral("Keyboard/")) &&
        relative != QStringLiteral("Econet.cfg") &&
        relative != QStringLiteral("AUNMap") &&
        relative != QStringLiteral("Phroms.cfg"))
      continue;
    const auto target = destination.filePath(relative);
    const QFileInfo info(target);
    if (info.exists()) {
      if (!info.isFile())
        return QObject::tr("Expected a file at %1.").arg(target);
      continue;
    }
    if (!destination.mkpath(info.absolutePath()) ||
        !QFile::copy(bundled, target))
      return QObject::tr("Could not copy a bundled data file to %1.")
          .arg(target);
  }
  return {};
}

// Build the preferences key for the startup ROM profile of this data folder.
QString StartupRomKey(const QString &userData) {
  const auto folder = QDir(userData).canonicalPath();
  return QStringLiteral("startupRoms/") +
         QString::fromLatin1(folder.toUtf8().toHex());
}

// Parse ROM assignments from a configuration file already read into memory.
bool ReadRomConfiguration(const QByteArray &bytes,
                          RomConfigFile &configuration) {
  constexpr qsizetype maxConfigSize = 1024 * 1024;
  if (bytes.size() > maxConfigSize)
    return false;
  std::istringstream input(bytes.toStdString());
  return configuration.Read(input);
}

// Resolve a ROM name against BeebFile, accepting Windows path separators.
QString StartupRomPath(const QDir &romFolder, const std::string &name) {
  QByteArray bytes(name.c_str());
  if (bytes.endsWith(ROM_WRITABLE))
    bytes.chop(QByteArray(ROM_WRITABLE).size());
  auto path = QFile::decodeName(bytes);
  if (QDir::isRelativePath(path))
    path.replace(QLatin1Char('\\'), QLatin1Char('/'));
  return romFolder.absoluteFilePath(path);
}

// Check that a ROM file is readable and satisfies the size rules for its bank.
bool IsReadableRom(const QDir &romFolder, const std::string &name, bool os) {
  if (os && QByteArray(name.c_str()).endsWith(ROM_WRITABLE))
    return false;
  const auto path = StartupRomPath(romFolder, name);
  if (QFile::encodeName(path).size() >= MAX_PATH || name.size() >= MAX_PATH ||
      !QFileInfo(path).isFile())
    return false;
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return false;
  const auto size = file.size();
  const bool supported =
      size == 16384 || (!os && (size == 8192 || size == 32768 ||
                                size == 65536 || size == 131072));
  return supported && file.read(size).size() == size;
}

// Find the user-data tree inside an unpacked BeebEm directory.
QString FindBeebEmData(const QDir &selected) {
  for (const auto &folder : {QStringLiteral("UserData"), QStringLiteral("BeebEm/UserData"),
                             QStringLiteral("."), QStringLiteral("BeebEm")}) {
    const QDir candidate(selected.filePath(folder));
    const auto dirs = candidate.entryList(QDir::Dirs | QDir::NoDotAndDotDot |
                                          QDir::NoSymLinks);
    if (dirs.contains(QStringLiteral("BeebFile"), Qt::CaseInsensitive))
      return candidate.canonicalPath();
  }
  return {};
}

// Copy supported BeebEm user files into the active Linux data directory.
QString CopyBeebEmData(const QDir &source, const QDir &destination, int &copied,
                       int &skipped) {
  const auto from = source.canonicalPath();
  const auto to = destination.canonicalPath();
  if (from.isEmpty() || to.isEmpty() || from == to ||
      to.startsWith(from + QLatin1Char('/')) ||
      from.startsWith(to + QLatin1Char('/')))
    return QObject::tr("Choose a BeebEm source folder separate from %1.").arg(destination.absolutePath());

  const QStringList folders{"BeebFile", "BeebState", "DiscIms", "Keyboard", "Phroms", "Tapes"};
  const QStringList rootFiles{"Econet.cfg", "AUNMap", "Phroms.cfg", "Roms.cfg", "Roms_Torch.cfg",
                              "Preferences.cfg", "Default.kmap", "DefaultUser.kmap",
                              "Logical.kmap", "ITLogical.kmap", "USLogical.kmap"};
  QStringList romNames;
  const auto roms = DefaultMachineRomConfig();
  for (int model = 0; model < MODEL_COUNT; ++model) {
    for (int slot = 0; slot <= ROM_BANK_COUNT; ++slot) {
      const auto &name = roms.GetFileName(static_cast<Model>(model), slot);
      if (name.empty() || name == BANK_EMPTY || name == BANK_RAM)
        continue;
      auto path = QFile::decodeName(name.c_str());
      path.replace(QLatin1Char('\\'), QLatin1Char('/'));
      if (path.endsWith(QString::fromLatin1(ROM_WRITABLE)))
        path.chop(QByteArray(ROM_WRITABLE).size());
      romNames.append(path);
    }
  }
  romNames.append(QStringList{"6502Tube.rom", "Z80.rom", "CCPN102.rom", "BIOS.rom",
                              "ARMeval_100.rom", "Sprow.rom"});
  const auto canonicalSpelling = [](const QStringList &known, const QString &name) {
    for (const auto &entry : known)
      if (entry.compare(name, Qt::CaseInsensitive) == 0)
        return entry;
    return QString();
  };

  const auto copy = [&](const QString &file, QString relative) -> QString {
    auto parts = relative.split(QLatin1Char('/'));
    if (parts.size() == 1) {
      const auto name = canonicalSpelling(rootFiles, parts.front());
      if (name.isEmpty()) return {};
      parts.front() = name;
    } else {
      const auto top = canonicalSpelling(folders, parts.front());
      if (top.isEmpty()) return {};
      parts.front() = top;
      if (top == QStringLiteral("BeebFile")) {
        const auto expected = canonicalSpelling(romNames, parts.mid(1).join(QLatin1Char('/')));
        if (!expected.isEmpty())
          parts = (top + QLatin1Char('/') + expected).split(QLatin1Char('/'));
      }
    }

    QDir target = destination;
    for (qsizetype index = 0; index + 1 < parts.size(); ++index) {
      const auto path = target.filePath(parts[index]);
      if (QFileInfo(path).isSymLink() || !target.mkpath(parts[index]))
        return QObject::tr("Could not safely create %1.").arg(path);
      target = QDir(path);
    }
    const auto path = target.filePath(parts.back());
    if (QFileInfo(path).isSymLink() || QFileInfo(path).exists()) {
      ++skipped;
      return {};
    }
    if (!QFile::copy(file, path))
      return QObject::tr("Could not copy %1 to %2.").arg(file, path);
    ++copied;
    return {};
  };

  QDirIterator rootFilesIterator(from, QDir::Files | QDir::NoSymLinks);
  while (rootFilesIterator.hasNext()) {
    const auto file = rootFilesIterator.next();
    const auto error = copy(file, source.relativeFilePath(file));
    if (!error.isEmpty()) return error;
  }
  const auto directories = source.entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
  for (const auto &directory : directories) {
    if (canonicalSpelling(folders, directory).isEmpty()) continue;
    QDirIterator files(source.filePath(directory), QDir::Files | QDir::NoSymLinks,
                       QDirIterator::Subdirectories);
    while (files.hasNext()) {
      const auto file = files.next();
      const auto error = copy(file, source.relativeFilePath(file));
      if (!error.isEmpty()) return error;
    }
  }
  return {};
}

// Prompt for a BeebEm source folder and report the import result.
bool ImportBeebEmData(QWidget *parent, const QDir &destination) {
  const auto title = QObject::tr("Import BeebEm User Data");
  const auto folder = QFileDialog::getExistingDirectory(
      parent, QObject::tr("Choose the unpacked Windows BeebEm folder"), QDir::homePath());
  if (folder.isEmpty()) return false;
  const auto source = FindBeebEmData(QDir(folder));
  if (source.isEmpty()) {
    QMessageBox::warning(parent, title, QObject::tr(
        "Choose an unpacked BeebEm folder containing UserData/BeebFile or BeebFile."));
    return false;
  }

  int copied = 0;
  int skipped = 0;
  QString error;
  QProgressDialog progress(QObject::tr("Copying data to %1…").arg(destination.absolutePath()),
                           QString(), 0, 0, parent);
  progress.setWindowTitle(title);
  progress.setWindowModality(Qt::ApplicationModal);
  progress.setWindowFlag(Qt::WindowCloseButtonHint, false);
  progress.setCancelButton(nullptr);
  progress.setMinimumDuration(0);
  QEventLoop loop;
  const auto worker = std::unique_ptr<QThread>(QThread::create([&] {
    error = CopyBeebEmData(QDir(source), destination, copied, skipped);
  }));
  QObject::connect(worker.get(), &QThread::finished, &loop, &QEventLoop::quit,
                   Qt::QueuedConnection);
  progress.show();
  worker->start();
  loop.exec();
  worker->wait();
  progress.hide();

  const auto counts = QObject::tr("Copied %1 file(s). Kept %2 existing file(s).")
                          .arg(copied).arg(skipped);
  if (!error.isEmpty()) {
    QMessageBox::warning(parent, title, counts + QStringLiteral("\n\n") + error);
    return false;
  }
  QMessageBox::information(parent, title, counts + QStringLiteral("\n\n") +
      QObject::tr("User-data folder: %1").arg(destination.absolutePath()));
  return true;
}

// Return the first unusable ROM assignment for the selected model.
int FirstInvalidModelRom(const RomConfigFile &config, Model model,
                         const QDir &romFolder) {
  for (int row = 0; row <= ROM_BANK_COUNT; ++row) {
    const auto &name = config.GetFileName(model, row);
    if (row && (name == BANK_EMPTY || name == BANK_RAM))
      continue;
    if (!IsReadableRom(romFolder, name, row == 0))
      return row;
  }
  return -1;
}

enum class MediaType { Disc, Tape, State, Unknown };

// Classify a local file by the image or snapshot extension.
MediaType MediaTypeForPath(const QString &path) {
  const auto extension = QFileInfo(path).suffix().toLower();
  if (extension == "ssd" || extension == "dsd" || extension == "fsd" ||
      extension == "adf" || extension == "adl" || extension == "img")
    return MediaType::Disc;
  if (extension == "uef" || extension == "csw")
    return MediaType::Tape;
  if (extension == "uefstate")
    return MediaType::State;
  return MediaType::Unknown;
}

// Match the ROM extensions offered by the ROM Configuration picker.
bool IsDroppedRom(const QString &path) {
  const auto extension = QFileInfo(path).suffix();
  return extension.compare("rom", Qt::CaseInsensitive) == 0 ||
         extension.compare("bin", Qt::CaseInsensitive) == 0;
}

// Accept a supported local media path from a Qt drop.
QString DroppedMediaPath(const QMimeData &data) {
  const auto urls = data.urls();
  if (urls.size() != 1 || !urls.front().isLocalFile())
    return {};
  const auto path = urls.front().toLocalFile();
  return IsDroppedRom(path) || MediaTypeForPath(path) != MediaType::Unknown
             ? path : QString{};
}

class DebugCommandLine final : public QLineEdit {
public:
  using QLineEdit::QLineEdit;

  // Store a debugger command for recall with the arrow keys.
  void RememberCommand() {
    if (!text().trimmed().isEmpty() &&
        (history.isEmpty() || history.last() != text())) {
      history.append(text());
      if (history.size() > 50)
        history.removeFirst();
    }
    position = history.size();
    draft.clear();
  }

protected:
  // Recall debugger history or pass the key through to the command line.
  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Up && !history.isEmpty()) {
      if (position == history.size())
        draft = text();
      if (position > 0)
        --position;
      setText(history[position]);
      event->accept();
    } else if (event->key() == Qt::Key_Down && position < history.size()) {
      ++position;
      setText(position == history.size() ? draft : history[position]);
      event->accept();
    } else {
      QLineEdit::keyPressEvent(event);
    }
  }

private:
  QStringList history;
  QString draft;
  qsizetype position = 0;
};

// This release of Stryker's Run can miss its sky palette update when
// vertical sync overlaps another IRQ. Hold the previous live frame for one
// refresh.
// Suppress an intermittent colour change in the Stryker's Run sky by holding the last cyan frame.
bool HoldStrykerSkyFrame(const unsigned *pixels, int width, int height,
                         bool &previousCyanSky) {
  const bool canHold = std::exchange(previousCyanSky, false);
  if (MachineType != Model::B || TeletextEnabled || width != 640 ||
      height != 256)
    return false;

  // Identify the running raster IRQ handler, regardless of the disc filename.
  constexpr unsigned char irqCheck[] = {0xad, 0x4d, 0xfe, 0x29, 0x82, 0xc9,
                                        0x82, 0xf0, 0x13, 0xad, 0x6d, 0xfe,
                                        0x29, 0xc0, 0xc9, 0xc0};
  constexpr unsigned char paletteReset[] = {0xa9, 0x01, 0x8d, 0x21, 0xfe,
                                            0xc6, 0x96, 0x68, 0xa8, 0x68,
                                            0xaa, 0x4c, 0x93, 0xdc};
  if (std::memcmp(WholeRam + 0x2f59, irqCheck, sizeof(irqCheck)) != 0 ||
      std::memcmp(WholeRam + 0x2fa1, paletteReset, sizeof(paletteReset)) != 0)
    return false;

  constexpr unsigned cyan = 0xff00ffff;
  constexpr unsigned magenta = 0xffff00ff;
  const auto colour = pixels[80 * BEEBEM_BITMAP_WIDTH + 320];
  if (colour != cyan && colour != magenta)
    return false;
  for (int y : {48, 80, 112}) {
    for (int x : {80, 240, 400, 560}) {
      if (pixels[y * BEEBEM_BITMAP_WIDTH + x] != colour)
        return false;
    }
  }

  previousCyanSky = colour == cyan;
  return canHold && colour == magenta;
}

class Display final : public QWidget {
public:
  // Create the emulator display widget and initialise its keyboard and mouse callbacks.
  explicit Display(QtKeyboard &keyboard) : keyboard(keyboard) {
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(320, 240);
    setAttribute(Qt::WA_OpaquePaintEvent);
  }

  // Copy the new emulator frame and schedule a widget repaint.
  void Present(const unsigned *pixels, int width, int height, bool teletext,
               const std::vector<int> &hiddenBootRows = {}) {
    const int textStart = ScreenAdjust + 36;
    const TextSelectionGrid nextGrid{
        textStart % BEEBEM_BITMAP_WIDTH, textStart / BEEBEM_BITMAP_WIDTH,
        CRTC_HorizontalDisplayed, CRTC_VerticalDisplayed, 20 / TeletextStyle};
    if (!teletext || nextGrid.columns != selectionGrid.columns ||
        nextGrid.rows != selectionGrid.rows || nextGrid.x != selectionGrid.x ||
        nextGrid.y != selectionGrid.y ||
        nextGrid.rowHeight != selectionGrid.rowHeight)
      ClearTextSelection();
    selectionGrid = nextGrid;
    teletextFrame = teletext;
    frame = QImage(reinterpret_cast<const uchar *>(pixels), width, height,
                   BEEBEM_BITMAP_WIDTH * sizeof(unsigned), QImage::Format_RGB32)
                .copy();
    if (teletext && !hiddenBootRows.empty()) {
      const int rowHeight = 20 / TeletextStyle;
      const int firstRow = static_cast<int>(ScreenAdjust / BEEBEM_BITMAP_WIDTH);
      QPainter painter(&frame);
      for (const int row : hiddenBootRows)
        painter.fillRect(0, firstRow + row * rowHeight, width, rowHeight,
                         Qt::black);
    }
    update();
  }

  // Choose how the emulated picture fits the display area.
  void SetAspect(bool preserve) {
    keepAspect = preserve;
    update();
  }

  // Enable or disable guest AMX mouse input.
  void SetAmxEnabled(bool enabled) {
    if (!enabled)
      ReleaseAmxCapture();
    AMXMouseEnabled = enabled;
    if (enabled)
      ClearTextSelection();
    AMXButtons = 0;
    AMXTargetX = AMXCurrentX;
    AMXTargetY = AMXCurrentY;
    AMXDeltaX = AMXDeltaY = 0;
    ClearTrigger(AMXTrigger);
    setMouseTracking(enabled || mouseJoystickEnabled);
  }

  // Control whether the AMX mouse can grab the host pointer.
  void SetAmxCaptureEnabled(bool enabled) {
    amxCaptureEnabled = enabled;
    if (!enabled)
      ReleaseAmxCapture();
  }

  // Enable mouse-driven joystick input and reset its previous state.
  void SetMouseJoystickEnabled(bool enabled) {
    mouseJoystickEnabled = enabled;
    if (enabled)
      ClearTextSelection();
    ResetMouseJoystick();
    setMouseTracking(enabled || AMXMouseEnabled);
  }

  // Return the current emulated joystick position from mouse input.
  QPoint MouseJoystickPosition(bool digital) const {
    return digital ? digitalJoystickPosition : analogueJoystickPosition;
  }

  // Return the mouse button state used for joystick fire.
  bool MouseJoystickFire(Qt::MouseButton button) const {
    return mouseJoystickButtons.testFlag(button);
  }
  std::function<bool(QKeyEvent *, bool)> breakoutKey;
  std::function<bool()> rightClickPaste;
  std::function<void(int, int, int)> copyTextSelection;

  // Enable text selection by dragging across the emulator display.
  void SetDragCopyEnabled(bool enabled) {
    dragCopyEnabled = enabled;
    if (!enabled)
      ClearTextSelection();
  }
  std::function<void()> releaseBreakoutKeys;
  std::function<bool()> escapePressed;

  // Hide or reveal the picture while Shift-Boot runs.
  void SetBootScreenHidden(bool hidden) {
    bootScreenHidden = hidden;
    if (hidden)
      ClearTextSelection();
    update();
  }

  // Set the emulated coordinate range used by AMX mouse movement.
  void SetAmxWidth(int width) { amxWidth = width; }
  // Set the AMX mouse movement adjustment percentage.
  void SetAmxAdjustment(int percent) { amxAdjustment = percent; }

  // Enable or disable interpolation when scaling the guest picture.
  void SetSmoothing(bool enabled) {
    smoothing = enabled;
    update();
  }

  // Limit interpolation to Mode 7 frames when enabled.
  void SetSmoothTeletextOnly(bool enabled) {
    smoothTeletextOnly = enabled;
    update();
  }

  // Return the source dimensions used for the visible emulated picture.
  QSize VisibleScreenSize() const { return ScreenViewport().size(); }

  // Scale the emulated picture to the requested capture dimensions.
  QImage RenderScreen(QSize size) const {
    if (frame.isNull() || size.isEmpty())
      return {};
    return frame.scaled(size, Qt::IgnoreAspectRatio,
                        SmoothFrame() ? Qt::SmoothTransformation
                                      : Qt::FastTransformation);
  }

protected:
  // Paint the guest picture and overlay the current text selection.
  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.fillRect(rect(), Qt::black);
    if (bootScreenHidden || frame.isNull())
      return;
    painter.setRenderHint(QPainter::SmoothPixmapTransform, SmoothFrame());
    const auto viewport = ScreenViewport();
    painter.drawImage(viewport, frame);
    if (selectionStart < 0 || !selectionMoved)
      return;
    painter.save();
    painter.setClipRect(viewport);
    painter.translate(viewport.x(), viewport.y());
    painter.scale(double(viewport.width()) / frame.width(),
                  double(viewport.height()) / frame.height());
    const int first = std::min(selectionStart, selectionEnd);
    const int last = std::max(selectionStart, selectionEnd);
    const int columns = selectionGrid.columns;
    for (int row = first / columns; row <= last / columns; ++row) {
      const int from = row == first / columns ? first % columns : 0;
      const int to = row == last / columns ? last % columns + 1 : columns;
      painter.fillRect(selectionGrid.x + from * TextSelectionGrid::columnWidth,
                       selectionGrid.y + row * selectionGrid.rowHeight,
                       (to - from) * TextSelectionGrid::columnWidth,
                       selectionGrid.rowHeight, QColor(80, 145, 255, 110));
    }
    painter.restore();
  }

  // Route a host key press to the BBC or to a frontend shortcut.
  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Escape &&
        (bootEscapePressed || (escapePressed && escapePressed()))) {
      bootEscapePressed = true;
      event->accept();
      return;
    }
    if (amxCaptured && (event->key() == Qt::Key_Escape ||
                        (event->key() == Qt::Key_Control &&
                         event->modifiers().testFlag(Qt::AltModifier)) ||
                        (event->key() == Qt::Key_Alt &&
                         event->modifiers().testFlag(Qt::ControlModifier)))) {
      ReleaseAmxCapture();
      keyboard.Release();
      event->accept();
      return;
    }
    if (breakoutKey && breakoutKey(event, true)) {
      event->accept();
      return;
    }
    if (mainWin->m_ShiftBooted && !event->isAutoRepeat()) {
      mainWin->m_ShiftBooted = false;
      BeebKeyUp(0, 0);
    }
    event->setAccepted(keyboard.Handle(*event, true));
  }
  // Release the guest binding associated with this host key.
  void keyReleaseEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Escape && bootEscapePressed) {
      if (!event->isAutoRepeat())
        bootEscapePressed = false;
      event->accept();
      return;
    }
    if (breakoutKey && breakoutKey(event, false)) {
      keyboard.Handle(*event, false);
      event->accept();
    } else {
      event->setAccepted(keyboard.Handle(*event, false));
    }
  }

  // Apply pointer movement to the active drag or mouse input.
  void mouseMoveEvent(QMouseEvent *event) override {
    if (selectionStart >= 0) {
      UpdateTextSelection(event->position());
      event->accept();
      return;
    }
    UpdateMouse(event);
  }
  // Start text selection, AMX input, or a clipboard action from a mouse press.
  void mousePressEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && dragCopyEnabled && teletextFrame &&
        !bootScreenHidden && !AMXMouseEnabled && !mouseJoystickEnabled &&
        !frame.isNull() && !ScreenViewport().isEmpty()) {
      const auto point = TextFramePoint(event->position());
      if (selectionGrid.Contains(point.x(), point.y())) {
        selectionStart = selectionEnd =
            selectionGrid.Cell(point.x(), point.y());
        selectionPress = event->position();
        selectionMoved = false;
        event->accept();
        return;
      }
    }
    if (event->button() == Qt::RightButton && !AMXMouseEnabled &&
        !mouseJoystickEnabled &&
        ScreenViewport().contains(event->position().toPoint()) &&
        rightClickPaste && rightClickPaste()) {
      event->accept();
      return;
    }
    if (AMXMouseEnabled && amxCaptureEnabled && !amxCaptured &&
        event->button() == Qt::LeftButton && StartAmxCapture()) {
      event->accept();
      return;
    }
    UpdateMouse(event);
  }
  // Handle a double-click on the custom widget.
  void mouseDoubleClickEvent(QMouseEvent *event) override {
    mousePressEvent(event);
  }
  // End the active click or drag and release any held input.
  void mouseReleaseEvent(QMouseEvent *event) override {
    if (event->button() == Qt::LeftButton && selectionStart >= 0) {
      UpdateTextSelection(event->position());
      const int first = selectionStart;
      const int last = selectionEnd;
      const bool copy = selectionMoved;
      ClearTextSelection();
      event->accept();
      if (copy && copyTextSelection)
        copyTextSelection(first, last, selectionGrid.columns);
      return;
    }
    UpdateMouse(event);
  }

  // Clear pointer-driven input when the mouse leaves the display.
  void leaveEvent(QEvent *event) override {
    if (!amxCaptured)
      AMXButtons = 0;
    ResetMouseJoystick();
    QWidget::leaveEvent(event);
  }

  // Release held guest input when the display loses focus.
  void focusOutEvent(QFocusEvent *event) override {
    bootEscapePressed = false;
    ClearTextSelection();
    ReleaseAmxCapture();
    keyboard.Release();
    if (releaseBreakoutKeys)
      releaseBreakoutKeys();
    AMXButtons = 0;
    ResetMouseJoystick();
    QWidget::focusOutEvent(event);
  }

private:
  // Translate pointer coordinates through the displayed frame to guest pixels.
  QPointF TextFramePoint(QPointF point) const {
    const auto viewport = ScreenViewport();
    return {(point.x() - viewport.x()) * frame.width() / viewport.width(),
            (point.y() - viewport.y()) * frame.height() / viewport.height()};
  }

  // Move the selection endpoint to the cell under the pointer.
  void UpdateTextSelection(QPointF position) {
    if (ScreenViewport().isEmpty())
      return;
    const auto point = TextFramePoint(position);
    selectionEnd = selectionGrid.Cell(point.x(), point.y());
    selectionMoved = selectionMoved || selectionEnd != selectionStart ||
                     (position - selectionPress).manhattanLength() >=
                         QApplication::startDragDistance();
    update();
  }

  // Remove the current selection and repaint the display.
  void ClearTextSelection() {
    if (selectionStart < 0)
      return;
    selectionStart = -1;
    selectionMoved = false;
    update();
  }

  TextSelectionGrid selectionGrid;
  QPointF selectionPress;
  int selectionStart = -1;
  int selectionEnd = -1;
  bool selectionMoved = false;
  bool dragCopyEnabled = false;

  // Check whether the current frame should be filtered when scaled.
  bool SmoothFrame() const {
    return smoothing && (!smoothTeletextOnly || teletextFrame);
  }

  // Calculate the on-screen rectangle occupied by the emulated picture.
  QRect ScreenViewport() const {
    QSize area = size();
    if (keepAspect) {
      area = QSize(4, 3);
      area.scale(size(), Qt::KeepAspectRatio);
    }
    QRect viewport(QPoint(), area);
    viewport.moveCenter(rect().center());
    return viewport;
  }

  // Grab the pointer for relative AMX movement.
  bool StartAmxCapture() {
    if (QApplication::platformName() != QStringLiteral("xcb"))
      return false;
    setFocus(Qt::MouseFocusReason);
    grabMouse(QCursor(Qt::BlankCursor));
    if (mouseGrabber() != this)
      return false;
    amxCaptured = true;
    ignoreCaptureClick = true;
    amxRemainder = QPointF();
    capturedPosition = ScreenViewport().center();
    ResetMouseJoystick();
    AMXButtons = 0;
    AMXTargetX = AMXCurrentX;
    AMXTargetY = AMXCurrentY;
    AMXDeltaX = AMXDeltaY = 0;
    QCursor::setPos(mapToGlobal(ScreenViewport().center()));
    return true;
  }

  // Release the pointer and restore normal mouse interaction.
  void ReleaseAmxCapture() {
    if (!amxCaptured)
      return;
    amxCaptured = false;
    if (mouseGrabber() == this)
      releaseMouse();
    AMXButtons = 0;
    AMXDeltaX = AMXDeltaY = 0;
    AMXTargetX = AMXCurrentX;
    AMXTargetY = AMXCurrentY;
    ClearTrigger(AMXTrigger);
  }

  // Centre the mouse joystick and clear its fire button.
  void ResetMouseJoystick() {
    haveMousePosition = false;
    mouseJoystickButtons = Qt::NoButton;
    analogueJoystickPosition = digitalJoystickPosition = QPoint(32768, 32768);
  }

  // Translate pointer position or movement into guest mouse or joystick input.
  void UpdateMouse(QMouseEvent *event) {
    const auto viewport = ScreenViewport();
    if ((!AMXMouseEnabled && !mouseJoystickEnabled) || viewport.isEmpty()) {
      event->ignore();
      return;
    }

    const auto center = mapToGlobal(viewport.center());
    QPointF delta;
    if (amxCaptured && event->type() == QEvent::MouseMove) {
      delta = event->globalPosition() - QPointF(center);
      capturedPosition.rx() =
          std::clamp(capturedPosition.x() + delta.x(), double(viewport.left()),
                     double(viewport.right() + 1));
      capturedPosition.ry() =
          std::clamp(capturedPosition.y() + delta.y(), double(viewport.top()),
                     double(viewport.bottom() + 1));
    }
    const auto position = amxCaptured ? capturedPosition : event->position();
    auto buttons = event->buttons();
    if (amxCaptured && ignoreCaptureClick) {
      if (!buttons.testFlag(Qt::LeftButton))
        ignoreCaptureClick = false;
      else
        buttons.setFlag(Qt::LeftButton, false);
    }
    const double x = std::clamp(
        (position.x() - viewport.left()) / viewport.width(), 0.0, 1.0);
    const double y = std::clamp(
        (position.y() - viewport.top()) / viewport.height(), 0.0, 1.0);
    if (mouseJoystickEnabled) {
      analogueJoystickPosition =
          QPoint(qRound((1.0 - x) * 65535), qRound((1.0 - y) * 65535));
      if (haveMousePosition) {
        const auto delta = position - previousMousePosition;
        if (delta.x() > 4.0)
          digitalJoystickPosition.setX(0);
        if (delta.x() < -4.0)
          digitalJoystickPosition.setX(65535);
        if (delta.y() > 4.0)
          digitalJoystickPosition.setY(0);
        if (delta.y() < -4.0)
          digitalJoystickPosition.setY(65535);
      }
      previousMousePosition = position;
      haveMousePosition = true;
      mouseJoystickButtons = buttons;
    }
    event->accept();
    if (!AMXMouseEnabled)
      return;
    const double scale = (100 + amxAdjustment) / 100.0;
    if (amxCaptured) {
      if (!delta.isNull()) {
        const double scaledX =
            delta.x() * amxWidth * scale / viewport.width() + amxRemainder.x();
        const double scaledY =
            delta.y() * 256 * scale / viewport.height() + amxRemainder.y();
        const int dx = static_cast<int>(scaledX);
        const int dy = static_cast<int>(scaledY);
        amxRemainder = QPointF(scaledX - dx, scaledY - dy);
        AMXDeltaX = std::clamp(AMXDeltaX + dx, -32768, 32768);
        AMXDeltaY = std::clamp(AMXDeltaY + dy, -32768, 32768);
        QCursor::setPos(center);
      }
    } else {
      AMXTargetX = static_cast<int>(x * amxWidth * scale);
      AMXTargetY = static_cast<int>(y * 256 * scale);
    }
    AMXButtons = (buttons.testFlag(Qt::LeftButton) ? AMX_LEFT_BUTTON : 0) |
                 (buttons.testFlag(Qt::MiddleButton) ? AMX_MIDDLE_BUTTON : 0) |
                 (buttons.testFlag(Qt::RightButton) ? AMX_RIGHT_BUTTON : 0);
    AMXMouseMovement();
  }

  QtKeyboard &keyboard;
  QImage frame;
  bool bootScreenHidden = false;
  bool bootEscapePressed = false;
  bool keepAspect = true;
  bool mouseJoystickEnabled = false;
  Qt::MouseButtons mouseJoystickButtons;
  bool haveMousePosition = false;
  QPointF previousMousePosition;
  QPoint analogueJoystickPosition{32768, 32768};
  QPoint digitalJoystickPosition{32768, 32768};
  bool smoothing = true;
  bool smoothTeletextOnly = false;
  bool teletextFrame = false;
  bool amxCaptureEnabled = false;
  bool amxCaptured = false;
  bool ignoreCaptureClick = false;
  QPointF amxRemainder;
  QPointF capturedPosition;
  int amxWidth = 320;
  int amxAdjustment = 30;
};

// Find the ROM configuration file for the active user-data folder.
QString RomConfiguration() {
  QString text =
      QStringLiteral("ROM directory\n%1\n\n")
          .arg(QFile::decodeName(
              (std::filesystem::path(mainWin->userPath) / "BeebFile").c_str()));
  for (int slot = 0; slot <= ROM_BANK_COUNT; ++slot) {
    const auto &file = RomConfig.GetFileName(MachineType, slot);
    if (file == BANK_EMPTY)
      continue;
    const auto label = slot == 0 ? QStringLiteral("OS")
                                 : QStringLiteral("Bank %1")
                                       .arg(ROM_BANK_COUNT - slot, 1, 16)
                                       .toUpper();
    text += label + QStringLiteral("    ") + QFile::decodeName(file.c_str()) +
            QLatin1Char('\n');
  }
  return text;
}

// Load the boot ROM required by the selected second processor.
QString LoadTubeRom(TubeDevice selected,
                    const std::filesystem::path &userData) {
  if (selected == TubeDevice::None)
    return {};
  const char *fileName = "6502Tube.rom";
  int size = 2048;
  auto loadRom = Load65C02BootRom;
  if (selected == TubeDevice::AcornZ80) {
    fileName = "Z80.rom";
    size = 4096;
    loadRom = LoadAcornZ80BootRom;
  } else if (selected == TubeDevice::TorchZ80) {
    fileName = "CCPN102.rom";
    size = 8192;
    loadRom = LoadTorchZ80BootRom;
  } else if (selected == TubeDevice::Master512CoPro) {
    fileName = "BIOS.rom";
    size = 16384;
    loadRom = LoadMaster512BootRom;
  } else if (selected == TubeDevice::AcornArm) {
    fileName = "ARMeval_100.rom";
    size = 16384;
    loadRom = LoadAcornArmBootRom;
  } else if (selected == TubeDevice::SprowArm) {
    fileName = "Sprow.rom";
    size = 524288;
    loadRom = LoadSprowBootRom;
  }
  const auto rom = userData / "BeebFile" / fileName;
  if (loadRom(rom.c_str()))
    return {};
  return QObject::tr("Install a readable %1-byte boot ROM at:\n%2")
      .arg(size)
      .arg(QFile::decodeName(rom.c_str()));
}

// Emit an optional diagnostic message during application shutdown.
void TraceShutdown(const char *message) {
  if (qEnvironmentVariableIntValue("BEEBEMMINT_TRACE_SHUTDOWN") > 0) {
    std::fprintf(stderr, "BeebEmMintQt shutdown: %s\n", message);
    std::fflush(stderr);
  }
}

// Return the embedded launch-options notice for terminal and in-app help.
const char *CommandLineHelp() {
  return
#include "CommandLineOptions.inc"
      ;
}

class Window final : public QMainWindow {
public:
  // Create the emulator window and connect menus, devices, and frame output.
  Window(BeebWin &host, const LaunchOptions &options,
         const RomConfigFile &baseRoms)
      : host(host),
        keyboard(QFile::decodeName(host.userPath.c_str()) + "/Keyboard",
                 !options.smoke, options.keySwap),
        launchRomModel(options.model), launchRomBase(baseRoms), tape(*this) {
    const bool smoke = options.smoke;
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
      if (options.banks[bank].Assigned())
        launchBankFiles[bank] =
            RomConfig.GetFileName(launchRomModel, ROM_BANK_COUNT - bank);
    }
    UpdateWindowTitle();
    screen = new Display(keyboard);
    screen->escapePressed = [this] {
      CancelPaste();
      return RevealBootScreen();
    };
    setCentralWidget(screen);
    setAcceptDrops(true);

    setWindowFlag(Qt::FramelessWindowHint);
    setAttribute(Qt::WA_Hover);
    setContentsMargins(MintWindowBorderWidth, MintWindowBorderWidth,
                       MintWindowBorderWidth, MintWindowBorderWidth);
    auto *header = new QWidget(this);
    auto *headerLayout = new QVBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(0);
    titleBar = new MintTitleBar(this, header);
    commandBar = new QMenuBar(header);
    commandBar->setNativeMenuBar(false);
    hardwareIndicator = new QLabel(commandBar);
    hardwareIndicator->setAlignment(Qt::AlignCenter);
    hardwareIndicator->setFixedWidth(28);
    // Align the icon with the title bar close button and lower it one logical pixel.
    hardwareIndicator->setContentsMargins(0, 2, 12, 0);
    hardwareIndicator->setPixmap(
        style()->standardIcon(QStyle::SP_ComputerIcon).pixmap(16, 16));
    hardwareIndicator->setAccessibleName(tr("Active hardware"));
    hardwareIndicator->installEventFilter(this);
    commandBar->setCornerWidget(hardwareIndicator, Qt::TopRightCorner);
    headerLayout->addWidget(titleBar);
    headerLayout->addWidget(commandBar);
    setMenuWidget(header);
    resize(820 + 2 * MintWindowBorderWidth,
           650 + 2 * MintWindowBorderWidth + titleBar->height());
    QtMenus menus(*commandBar);
    const char *importIds[] = {"IDM_DISC_IMPORT_0", "IDM_DISC_IMPORT_1",
                               "IDM_DISC_IMPORT_2", "IDM_DISC_IMPORT_3"};
    const char *exportIds[] = {"IDM_DISC_EXPORT_0", "IDM_DISC_EXPORT_1",
                               "IDM_DISC_EXPORT_2", "IDM_DISC_EXPORT_3"};
    for (int slot = 0; slot < 4; ++slot) {
      importFiles[slot] = menus.Action(importIds[slot]);
      exportFiles[slot] = menus.Action(exportIds[slot]);
      connect(importFiles[slot], &QAction::triggered, this,
              [this, slot] { ChooseImport(slot); });
      connect(exportFiles[slot], &QAction::triggered, this,
              [this, slot] { ChooseExport(slot); });
    }
    const char *loadIds[] = {"IDM_LOADDISC0", "IDM_LOADDISC1"};
    const char *ejectIds[] = {"IDM_EJECTDISC0", "IDM_EJECTDISC1"};
    const char *newIds[] = {"IDM_NEWDISC0", "IDM_NEWDISC1"};
    const char *protectIds[] = {"IDM_WRITE_PROTECT_DISC0",
                                "IDM_WRITE_PROTECT_DISC1"};
    for (int drive = 0; drive < 2; ++drive) {
      Bind(menus, loadIds[drive], [this, drive] { ChooseDisc(drive); });
      Bind(menus, newIds[drive], [this, drive] { ChooseNewDisc(drive); });
      protect[drive] =
          Toggle(menus, protectIds[drive], true, [this, drive](bool on) {
            const auto error = SetDiscWriteProtection(drive, on);
            if (!error.isEmpty())
              QMessageBox::warning(this, tr("Write Protect"), error);
            UpdateDrive(drive);
            screen->setFocus();
          });
      eject[drive] = menus.Action(ejectIds[drive]);
      connect(eject[drive], &QAction::triggered, this, [this, drive] {
        if (!EjectDisc(drive)) {
          QMessageBox::warning(
              this, tr("Disc busy"),
              tr("Try again after the disc activity finishes."));
        }
        UpdateDrive(drive);
        screen->setFocus();
      });
      labels[drive] = new QLabel;
      labels[drive]->setTextFormat(Qt::PlainText);
      labels[drive]->setSizePolicy(QSizePolicy::Ignored,
                                   QSizePolicy::Preferred);
      statusBar()->addPermanentWidget(labels[drive], 1);
      UpdateDrive(drive);
    }
    activeMediaLabel = new QLabel;
    activeMediaLabel->setTextFormat(Qt::PlainText);
    activeMediaLabel->setSizePolicy(QSizePolicy::Ignored,
                                    QSizePolicy::Preferred);
    statusBar()->addPermanentWidget(activeMediaLabel, 1);
    activeMediaLabel->hide();
    Bind(menus, "IDM_RUNDISC", [this] { ChooseDisc(0, true); });
    Bind(menus, "IDM_EXIT", [this] { close(); });
    Bind(menus, "IDM_LOADSTATE", [this] { ChooseState(false); });
    Bind(menus, "IDM_SAVESTATE", [this] { ChooseState(true); });
    Bind(menus, "IDM_QUICKLOAD", [this] { RestoreQuick(); });
    Bind(menus, "IDM_QUICKSAVE", [this] { SaveQuick(); });
    Bind(menus, "IDM_MINT_STATE_BROWSER", [this] { BrowseSaveStates(); });
    Bind(menus, "IDM_FILE_RESET", [this] { ResetMachine(); });
    Bind(menus, "IDM_ROMCONFIG", [this] { ShowRomConfiguration(); });
    menus.Action("IDM_ABOUT")->setText(tr("&About BeebEmMint"));
    Bind(menus, "IDM_ABOUT", [this] { ShowAbout(); });
    Bind(menus, "IDM_MINT_CHANGES", [this] {
      ShowTextFile(this, tr("BeebEmMint Changes"), "Changes.txt",
                   tr("Could not read the changes file at %1."),
                   Qt::ScrollBarAsNeeded);
    });
    Bind(menus, "IDM_MINT_ACKNOWLEDGEMENTS", [this] {
      ShowTextFile(this, tr("Acknowledgements"), "Acknowledgements.txt",
                   tr("Could not read the acknowledgements file at %1."),
                   Qt::ScrollBarAsNeeded);
    });
    Bind(menus, "IDM_VIEWREADME", [this] {
      const QUrl website(
          QStringLiteral("http://www.mkw.me.uk/beebem/index.html"));
      if (!QDesktopServices::openUrl(website)) {
        QMessageBox::warning(this, tr("Help"),
                             tr("Could not open the BeebEm website."));
      }
    });
    Bind(menus, "IDM_MINT_COMMAND_LINE", [this] {
      ShowTextFile(this, tr("Command line options"), "CommandLineOptions.txt",
                   tr("Could not read the command line options file at %1."),
                   Qt::ScrollBarAsNeeded);
    });
    keyboard.BindMenu(menus, this);
    SetupDisplayMenus(menus);
    SetupSpeedMenu(menus);
    debuggerAction = menus.Action("IDM_SHOWDEBUGGER");
    connect(debuggerAction, &QAction::triggered, this,
            [this] { ShowDebugger(); });
    SetupSoundMenu(menus);
    tape.BindMenus(menus);
    SetupPrinterMenus(menus);
    SetupSerialMenus(menus);
    SetupAmxMenus(menus, smoke, options.amx);
    Bind(menus, "IDM_CONFIGURE_JOYSTICK", [this] { ConfigureJoysticks(); });
    SetupHardwareMenus(menus);
    SetupModelMenus(menus);
    SetupTubeMenu(menus);
    RTCSetCMOSDefaults(Model::Master128);
    RTCSetCMOSDefaults(Model::MasterET);
    SetupCaptureMenu(menus);
    SetupVideoCaptureMenu(menus);

    timing.start();
    SetupPreferences(menus, smoke);
    recentMediaMenu = menus.Action("IDM_MINT_RECENT_MEDIA")->menu();
    if (preferencesEnabled) {
      QSettings settings("BeebEmMint", "BeebEmMint");
      recentMedia = settings.value("media/recent").toList().mid(0, 10);
    }
    connect(recentMediaMenu, &QMenu::aboutToShow, this, &Window::PopulateRecentMedia);
    tape.mediaOpened = [this](const QString &path, const ZipMediaMember &member) {
      RememberMedia(path, member, true, 0, false);
    };
    Bind(menus, "IDM_MINT_COPY_DIAGNOSTICS", [this] { CopyDiagnostics(); });
    UpdateFdcMenu();

    host.presentFrame = [this](const unsigned *pixels, int width, int height) {
      CaptureVideoFrame(pixels, width, height);
      const bool frameIsTeletext = this->host.FrameIsTeletext();
      if ((bootDisplay.Active() || !bootBannerText.empty()) &&
          frameIsTeletext != TeletextEnabled) {
        bootDisplay.ResetObservation();
        return;
      }
      std::vector<int> hiddenBootRows;
      const bool revealed =
          ObserveDiscBootFrame(pixels, width, height, hiddenBootRows);
      const auto now = timing.nsecsElapsed();
      if (!revealed && fpsLimit &&
          now - lastPresentation < 1'000'000'000 / fpsLimit)
        return;
      lastPresentation = now;
      if (!revealed &&
          HoldStrykerSkyFrame(pixels, width, height, previousStrykerCyanSky))
        return;
      ++presentedFrames;
      screen->Present(pixels, width, height, frameIsTeletext, hiddenBootRows);
      if (revealed) {
        screen->SetBootScreenHidden(false);
        SetBootPlaybackMuted(false);
      }
    };
    rateClock.start();
    screen->setFocus();
  }

  // Enable JIM RAM after saved hardware choices have been applied.
  QString EnableLaunchJimRam(JimRam::Card card) {
    const auto conflict = JimDeviceConflict(true);
    if (!conflict.isEmpty())
      return conflict;
    if (JimRam::Active != card) {
      jimRamLaunchPreference = JimRam::Active;
      JimRam::Select(card);
      UpdateJimRamActions();
    }
    return {};
  }

  // Apply startup hardware selections and initialise Econet if requested.
  bool ApplyLaunchHardware(const LaunchOptions &options) {
    econetRequested = options.econet;
    econetStationOverride = options.station;
    if (MachineType != Model::B || TubeType != TubeDevice::None ||
        econetRequested) {
      ResetMachine();
      UpdateDrive(0);
      UpdateDrive(1);
    }
    return EconetEnabled ||
           (!econetRequested && MachineType != Model::MasterET);
  }

  // Keep emulation running while hiding startup video and sound. A deadline restores the display.
  void StartBootSkip() {
    bootDisplay.Start();
    StopHostSpeech();
    SetBootPlaybackMuted(true);
    bootSkipDeadline = timing.nsecsElapsed() + 8'000'000'000LL;
    screen->SetBootScreenHidden(true);
  }

  // Queue script text for the clipboard input path once the guest reaches a BASIC prompt.
  QString QueueBootScript(const QString &path) {
    if (!FindKeyboardBuffer() || TubeType == TubeDevice::AcornZ80 ||
        TubeType == TubeDevice::TorchZ80 ||
        TubeType == TubeDevice::Master512CoPro ||
        TubeType == TubeDevice::AcornArm || TubeType == TubeDevice::SprowArm)
      return tr("Startup scripts need a supported BBC MOS keyboard buffer and "
                "a BASIC prompt.");
    constexpr qsizetype maxScriptBytes = 64 * 1024;
    QFile file(path);
    if (!QFileInfo(path).isFile() || !file.open(QIODevice::ReadOnly))
      return tr("Could not read startup script %1.").arg(path);
    const auto raw = file.read(maxScriptBytes + 1);
    if (file.error() != QFileDevice::NoError)
      return tr("Could not read startup script %1.").arg(path);
    if (raw.size() > maxScriptBytes || !file.atEnd())
      return tr("Start-up scripts are limited to 64 KiB.");
    auto text = QString::fromUtf8(raw);
    if (text.startsWith(QChar(0xfeff)))
      text.remove(0, 1);
    bool skipped = false;
    auto bytes = ClipboardTextForBbc(text, skipped);
    if (skipped || bytes.trimmed().isEmpty())
      return tr("Startup script %1 must contain printable BBC keyboard text.")
          .arg(path);
    if (!bytes.endsWith('\r'))
      bytes.append('\r');
    pasteBytes = std::move(bytes);
    pasteOffset = 0;
    bootScriptStartFrame = host.frames;
    bootScriptWaiting = true;
    statusBar()->showMessage(
        tr("Waiting for BASIC to run the startup script. Press Esc to cancel."),
        5000);
    return {};
  }

  // Stop devices and child processes before destroying the widgets they use.
  ~Window() override {
    TraceShutdown("closing emulator devices");
    if (hardDriveImport) {
      hardDriveImport->disconnect(this);
      delete hardDriveImport;
    }
    HostVduOutput = {};
    StopHostSpeech();
    if (hostSpeechProcess.state() != QProcess::NotRunning)
      hostSpeechProcess.waitForFinished(1000);
    SCSISetFolder(nullptr);
    IDESetFolder(nullptr);
    Music5000Reset();
    SpeechStop();
    TeletextClose();
    PrinterDisable();
    SerialClose();
    if (videoEncoder.state() != QProcess::NotRunning) {
      videoEncoder.disconnect(this);
      videoEncoder.kill();
      videoEncoder.waitForFinished(1000);
    }
    host.printerOutput = {};
    host.debugTrace = {};
    DebugInfoOutput = {};
    DebugEnabled = false;
    host.presentFrame = {};
    host.captureAudio = {};
    delete takeCentralWidget();
    TraceShutdown("emulator devices closed");
  }

  // Open a disc, tape, or snapshot and optionally Shift-Boot the disc.
  bool OpenMedia(const QString &path, int drive, bool boot, QString &error,
                 std::unique_ptr<QTemporaryDir> archiveStorage = {},
                 const QString &archivePath = {}, const ZipMediaMember &member = {}) {
    error.clear();
    const auto type = MediaTypeForPath(path);
    if (type == MediaType::Unknown ||
        (type != MediaType::Disc && (drive != 0 || boot))) {
      error = tr("Choose a disc image, cassette image, or .uefstate snapshot. "
                 "Drive and boot options apply to discs.");
      return false;
    }
    if (!QFileInfo(path).isFile()) {
      error = tr("Could not open %1.").arg(path);
      return false;
    }
    if (type == MediaType::Tape) {
      if (!tape.Open(path, error))
        return false;
    } else if (type == MediaType::State) {
      if (!tape.ConfirmReplace())
        return false;
      error = LoadMachineState(path);
      if (!error.isEmpty())
        return false;
      stateFolder = QFileInfo(path).absolutePath();
      StateResult({}, true);
    } else {
      std::string discError;
      if (!LoadDisc(path, drive, &discError)) {
        error = QString::fromStdString(discError);
        return false;
      }
      // Keep the extracted file alive as soon as the image is mounted, even if boot setup fails.
      if (archiveStorage)
        zipDiscs[drive] = std::move(archiveStorage);
      discFolder = QFileInfo(archivePath.isEmpty() ? path : archivePath).absolutePath();
      if (boot) {
        int bootFilingSystem = -1;
        if (drive == 0 && TubeType == TubeDevice::Master512CoPro &&
            DiscInfo[drive].Type == DiscType::ADFS) {
          bootFilingSystem = FindMasterAdfsRom();
          if (bootFilingSystem < 0) {
            error = tr("Booting this disc requires an enabled Acorn ADFS ROM. "
                       "Check Hardware → Edit ROM Configuration.");
            return false;
          }
        }
        ResetMachine(true);
        if (bootFilingSystem >= 0)
          RTCSetBootFilingSystem(bootFilingSystem);
      }
      RememberMedia(archivePath.isEmpty() ? path : archivePath, member, false, drive, boot);
    }
    screen->setFocus();
    return true;
  }

  // Mount a disc and apply the current write-protection policy.
  bool LoadDisc(const QString &path, int drive, std::string *error = nullptr) {
    if (IsMountedDiscWritable(1 - drive) &&
        IsDiscMountedInDrive(path, 1 - drive)) {
      if (error)
        *error = tr("This image is writable in the other drive. Eject it there "
                    "first.")
                     .toStdString();
      return false;
    }
    const auto local = QFile::encodeName(path);
    if (!MountDisc(host, local.constData(), drive, error))
      return false;
    if (!protectOnLoad && !IsZipMediaPath(path) &&
        DiscInfo[drive].Type != DiscType::FSD) {
      const auto warning = SetDiscWriteProtection(drive, false);
      if (!warning.isEmpty())
        statusBar()->showMessage(warning, 4500);
    }
    UpdateDrive(drive);
    return true;
  }

  // Exercise menu wiring and the enabled and checked states of actions.
  bool TestMenus(const QString &path, const QString &badPath) {
    if (!QtMenus::Verify(*commandBar))
      return false;
    auto *smoothing = findChild<QAction *>("IDM_DXSMOOTHING");
    auto *teletextOnly = findChild<QAction *>("IDM_DXSMOOTHMODE7ONLY");
    if (!smoothing || !smoothing->isEnabled() || !smoothing->isChecked() ||
        !teletextOnly || !teletextOnly->isEnabled() ||
        teletextOnly->isChecked())
      return false;
    std::array<unsigned, 2 * BEEBEM_BITMAP_WIDTH> sample{};
    sample[1] = sample[BEEBEM_BITMAP_WIDTH + 1] = 0xffffff;
    const QSize outputSize(8, 8);
    screen->Present(sample.data(), 2, 2, true);
    const auto smooth = screen->RenderScreen(outputSize);
    smoothing->trigger();
    const auto nearest = screen->RenderScreen(outputSize);
    if (smooth == nearest)
      return false;
    smoothing->trigger();
    teletextOnly->trigger();
    screen->Present(sample.data(), 2, 2, false);
    if (screen->RenderScreen(outputSize) != nearest)
      return false;
    screen->Present(sample.data(), 2, 2, true);
    if (screen->RenderScreen(outputSize) != smooth)
      return false;
    teletextOnly->trigger();
    auto *pause = findChild<QAction *>("IDM_PAUSE");
    auto *doubleSpeed = findChild<QAction *>("IDM_FIXEDSPEED2");
    auto *realTime = findChild<QAction *>("IDM_REALTIME");
    auto *loadTape = findChild<QAction *>("IDM_LOADTAPE");
    if (!pause || !doubleSpeed || !realTime || !loadTape ||
        !loadTape->isEnabled())
      return false;
    pause->trigger();
    if (!paused)
      return false;
    pause->trigger();
    if (paused)
      return false;
    doubleSpeed->trigger();
    if (speed != 2.0)
      return false;
    realTime->trigger();
    if (speed != 1.0)
      return false;
    for (int drive = 0; drive < 2; ++drive) {
      QString openError;
      if (!OpenMedia(path, drive, false, openError) ||
          !eject[drive]->isEnabled() || IsMountedDiscWritable(drive) ||
          LoadDisc(badPath, drive) || !DiscInfo[drive].Loaded ||
          QFile::decodeName(DiscInfo[drive].FileName) != path)
        return false;
      eject[drive]->trigger();
      if (DiscInfo[drive].Loaded || eject[drive]->isEnabled())
        return false;
    }
    auto *solidisk = findChild<QAction *>("IDM_SOLIDISK_SWRAM_BOARD");
    auto *rtc = findChild<QAction *>("IDM_USER_PORT_RTC_MODULE");
    auto *links = findChild<QAction *>("IDM_SET_KEYBOARD_LINKS");
    auto *floppy = findChild<QAction *>("IDM_FLOPPY_DRIVE");
    auto *breakout = findChild<QAction *>("IDM_BREAKOUT");
    if (!floppy || !breakout || !breakout->isEnabled())
      return false;
    const bool floppyWasEnabled = Disc8271Enabled;
    floppy->trigger();
    if (Disc8271Enabled == floppyWasEnabled ||
        floppy->isChecked() != Disc8271Enabled)
      return false;
    floppy->trigger();
    if (Disc8271Enabled != floppyWasEnabled)
      return false;
    if (!links || !links->isEnabled() || !solidisk || !rtc)
      return false;
    for (const auto &[action, flag] :
         {std::pair{solidisk, &SolidiskSWRAMBoardEnabled},
          std::pair{rtc, &UserPortRTCEnabled}}) {
      const bool original = *flag;
      action->trigger();
      if (*flag == original || action->isChecked() != *flag)
        return false;
      action->trigger();
      if (*flag != original)
        return false;
    }
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
      const bool original = RomWritable[bank];
      writableRomActions[bank]->trigger();
      if (RomWritable[bank] == original)
        return false;
      writableRomActions[bank]->trigger();
      if (RomWritable[bank] != original)
        return false;
    }
    if (!keyboard.VerifyMaps(QFileInfo(path).absolutePath()))
      return false;
    if (!TestMenuPreferences(QFileInfo(path).absolutePath()))
      return false;
    const auto roms = RomConfiguration();
    return roms.contains(QStringLiteral("OS12.rom")) &&
           roms.contains(QStringLiteral("BASIC2.rom")) &&
           roms.contains(QStringLiteral("DNFS.rom"));
  }

  // Check that menu selections survive a preferences round trip.
  bool TestMenuPreferences(const QString &folder) {
    QSettings saved(QDir(folder).filePath("menu-preferences.ini"),
                    QSettings::IniFormat);
    auto *speed2 = findChild<QAction *>("IDM_FIXEDSPEED2");
    auto *green = findChild<QAction *>("IDM_GREEN_LEDS");
    auto *volume = findChild<QAction *>("IDM_MEDIUMVOLUME");
    auto *relay = findChild<QAction *>("IDM_SFX_RELAY");
    if (!speed2 || !green || !volume || !relay)
      return false;

    const bool expectedRelay = !relay->isChecked();
    auto *previousVolume = volume->actionGroup()->checkedAction();
    speed2->trigger();
    green->trigger();
    volume->trigger();
    relay->trigger();
    WriteMenuPreferences(saved);
    saved.sync();
    if (saved.status() != QSettings::NoError)
      return false;

    findChild<QAction *>("IDM_REALTIME")->trigger();
    findChild<QAction *>("IDM_RED_LEDS")->trigger();
    findChild<QAction *>("IDM_FULLVOLUME")->trigger();
    relay->trigger();
    const QSettings reloaded(saved.fileName(), QSettings::IniFormat);
    RestoreMenuPreferences(reloaded);
    const bool restored = speed == 2.0 && host.greenDiscLEDs &&
                          SoundVolume == 50 &&
                          RelaySoundEnabled == expectedRelay;
    findChild<QAction *>("IDM_REALTIME")->trigger();
    findChild<QAction *>("IDM_RED_LEDS")->trigger();
    if (previousVolume)
      previousVolume->trigger();
    relay->trigger();
    return restored;
  }

  // Send a key event through the normal display input path for testing.
  void TestKey(bool down, bool star = false) {
    QKeyEvent event(down ? QEvent::KeyPress : QEvent::KeyRelease,
                    star ? Qt::Key_Asterisk : Qt::Key_A,
                    star ? Qt::ShiftModifier : Qt::NoModifier,
                    (star ? KEY_8 : KEY_A) + 8, 0, 0, star ? "*" : "a");
    QApplication::sendEvent(screen, &event);
  }

  // Exercise snapshot saving, loading, and restoration checks.
  bool TestStates(const QString &folder, const QString &disc) {
    // Install a 6502 loop that increments a 16-bit counter in main RAM.
    constexpr int start = 0x6000;
    constexpr int counter = 0x6011; // high byte
    const unsigned char program[] = {
        0xee, 0x10, 0x60, // INC &6010
        0xd0, 0x03,       // BNE loop
        0xee, 0x11, 0x60, // INC &6011
        0x4c, 0x00, 0x60, // JMP &6000
    };
    std::copy(std::begin(program), std::end(program), WholeRam + start);
    ProgramCounter = start;
    RunMachineBatch(host);
    const int savedPc = ProgramCounter;
    const auto savedByte = WholeRam[counter];
    const auto path = QDir(folder).filePath("running.uefstate");
    if (!LoadDisc(disc, 1) || !SaveMachineState(path).isEmpty() ||
        !EjectDisc(1))
      return false;
    WholeRam[start] = 0xea;
    WholeRam[counter] ^= 0xff;
    ProgramCounter = 0xc000;
    const auto restoreError = LoadMachineState(path);
    if (!restoreError.isEmpty())
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s",
                   qPrintable(restoreError));
    if (!restoreError.isEmpty() || ProgramCounter != savedPc ||
        WholeRam[counter] != savedByte || WholeRam[start] != 0xee ||
        !DiscInfo[1].Loaded || IsMountedDiscWritable(1))
      return false;
    RunMachineBatch(host);
    if (WholeRam[counter] == savedByte) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Restored counter did not continue");
      return false;
    }

    const auto directory = QDir(folder).filePath("quick");
    const auto first = WholeRam[counter];
    if (const auto error = SaveQuickState(directory); !error.isEmpty()) {
      SDL_Log("Save quick: %s", qPrintable(error));
      return false;
    }
    WholeRam[counter] ^= 0xff;
    if (const auto error = SaveQuickState(directory); !error.isEmpty()) {
      SDL_Log("Save quick: %s", qPrintable(error));
      return false;
    }
    const auto second = WholeRam[counter];
    WholeRam[counter] = first;
    const auto quick = LoadQuickState(directory);
    if (!quick.isEmpty())
      SDL_Log("Load quick: %s", qPrintable(quick));
    if (!quick.isEmpty() || WholeRam[counter] != second)
      return false;
    if (!LoadMachineState(QDir(directory).filePath("quicksave9.uefstate"))
             .isEmpty() ||
        WholeRam[counter] != first)
      return false;

    // Exercise the Windows 4.23 System VIA block shape, which omits the shift
    // trigger.
    QFile native(path);
    if (!native.open(QIODevice::ReadOnly))
      return false;
    auto fixture = native.readAll();
    native.close();
    bool edited = false;
    for (qsizetype offset = 12; offset + 6 <= fixture.size();) {
      const auto id = qFromLittleEndian<uint16_t>(fixture.constData() + offset);
      const auto length =
          qFromLittleEndian<uint32_t>(fixture.constData() + offset + 2);
      if (id == 0x0467 && length == 30 && fixture[offset + 6] == 0) {
        qToLittleEndian<uint32_t>(26, fixture.data() + offset + 2);
        fixture.remove(offset + 6 + 26, 4);
        edited = true;
        break;
      }
      offset += 6 + length;
    }
    if (!edited)
      return false;
    QFile compatible(QDir(folder).filePath("compatible.uefstate"));
    if (!compatible.open(QIODevice::WriteOnly) ||
        compatible.write(fixture) != fixture.size())
      return false;
    compatible.close();
    if (!LoadMachineState(compatible.fileName()).isEmpty() ||
        WholeRam[counter] != savedByte || ProgramCounter != savedPc)
      return false;
    if (!compatible.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        compatible.write(fixture.constData(), fixture.size() - 1) !=
            fixture.size() - 1)
      return false;
    compatible.close();
    const auto rejected = !LoadMachineState(compatible.fileName()).isEmpty();
    if (!rejected || WholeRam[counter] != savedByte ||
        ProgramCounter != savedPc || !DiscInfo[1].Loaded)
      return false;
    const auto movedDisc = disc + ".missing";
    if (!QFile::rename(disc, movedDisc))
      return false;
    const auto missingMedia = !LoadMachineState(path).isEmpty();
    if (!QFile::rename(movedDisc, disc) || !missingMedia ||
        WholeRam[counter] != savedByte || ProgramCounter != savedPc ||
        !DiscInfo[1].Loaded)
      return false;
    SDL_Log("UEF state round trip, Windows VIA layout, quick saves and "
            "invalid-file rejection passed");
    return true;
  }

  // Exercise cassette playback, recording, and tape errors.
  bool TestTape(const QString &folder) {
    // Build an Acorn cassette block with real header and data CRCs.
    QByteArray uef("UEF File!\0\x0a\x00", 12);
    auto le = [](quint32 value, int count) {
      QByteArray bytes;
      for (int i = 0; i < count; ++i)
        bytes.append(char(value >> (i * 8)));
      return bytes;
    };
    auto append = [&](int type, const QByteArray &data) {
      uef += le(type, 2) + le(data.size(), 4) + data;
    };
    auto crc = [](const QByteArray &bytes) {
      quint16 value = 0;
      for (unsigned char byte : bytes) {
        value ^= quint16(byte) << 8;
        for (int bit = 0; bit < 8; ++bit)
          value = (value & 0x8000) ? (value << 1) ^ 0x1021 : value << 1;
      }
      return QByteArray(1, char(value >> 8)) + char(value);
    };
    const QByteArray header = QByteArray("TEST\0", 5) + le(0x6000, 4) +
                              le(0x6000, 4) + le(0, 2) + le(6, 2) +
                              le(0x80, 1) + le(0, 4);
    const QByteArray program("\xa9\xa7\x8d\x00\x70\x60", 6);
    append(0x110, le(6000, 2));
    append(0x100,
           QByteArray(1, '*') + header + crc(header) + program + crc(program));
    append(0x110, le(1200, 2));

    const QString path = QDir(folder).filePath("test.uef");
    const auto local = QFile::encodeName(path);
    auto *compressed = gzopen(local.constData(), "wb");
    if (!compressed)
      return false;
    const int written = gzwrite(compressed, uef.constData(), uef.size());
    if (gzclose(compressed) != Z_OK || written != uef.size())
      return false;

    ResetMachine();
    for (const unsigned boot = host.frames + 250;
         host.frames < boot && !host.failed;)
      RunMachineBatch(host);
    QString error;
    if (!tape.Load(path, error) || TapeMap.empty() ||
        TapeMap.front().desc.find("TEST") == std::string::npos) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Could not open test cassette: %s", qPrintable(error));
      return false;
    }
    QFile raw(QDir(folder).filePath("plain.uef"));
    if (!raw.open(QIODevice::WriteOnly) || raw.write(uef) != uef.size())
      return false;
    raw.close();
    if (!tape.Load(raw.fileName(), error) || TapeMap.empty() ||
        !tape.Load(path, error))
      return false;
    const auto tapeState = QDir(folder).filePath("tape.uefstate");
    if (SaveMachineState(tapeState).isEmpty())
      return false;
    SerialStopTape();
    SetTapePosition(123);
    if (!SaveMachineState(tapeState).isEmpty())
      return false;
    RewindTape();
    if (!LoadMachineState(tapeState).isEmpty() ||
        SerialGetTapeState() != SerialTapeState::Stopped ||
        SerialGetTapeClock() != 123 || QFile::decodeName(TapeFileName) != path)
      return false;
    RewindTape();

    QFile bad(QDir(folder).filePath("broken.uef"));
    uef.chop(1);
    if (!bad.open(QIODevice::WriteOnly) || bad.write(uef) != uef.size())
      return false;
    bad.close();
    if (tape.Load(bad.fileName(), error) ||
        QFile::decodeName(TapeFileName) != path)
      return false;

    SerialStopTape();
    SerialULAWrite(0x80);
    RunMachineBatch(host);
    if (SerialGetTapeClock() != 0)
      return false;
    RewindTape();
    SerialPlayTape();
    SerialULAWrite(0);
    SetTapeSpeed(TapeClockSpeeds[2]);

    auto runGuest = [&] {
      // Use the BBC MOS entry point to select tape and load through the 6850.
      const unsigned char command[] = {
          0xa2, 0x20, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "TAPE"
          0xa2, 0x28, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "LOAD TEST 6000"
          0xa9, 0x5a, 0x8d, 0x00, 0x70, 0x4c, 0x13, 0x50,
      };
      std::copy(std::begin(command), std::end(command), WholeRam + 0x5000);
      std::memcpy(WholeRam + 0x5020, "TAPE\r", 5);
      std::memcpy(WholeRam + 0x5028, "LOAD TEST 6000\r", 15);
      std::memset(WholeRam + 0x6000, 0, 6);
      WholeRam[0x7000] = 0;
      ProgramCounter = 0x5000;
      for (int i = 0; i < 1800 && !host.failed && WholeRam[0x7000] != 0x5a; ++i)
        RunMachineBatch(host);
      if (WholeRam[0x7000] != 0x5a ||
          std::memcmp(WholeRam + 0x6000, program.constData(), 6)) {
        SDL_LogError(
            SDL_LOG_CATEGORY_APPLICATION,
            "BBC MOS cassette LOAD failed at PC %04x, tape position %d",
            ProgramCounter, SerialGetTapeClock());
        return false;
      }
      return true;
    };
    if (!runGuest())
      return false;

    const QByteArray contents =
        QByteArray(1, '*') + header + crc(header) + program + crc(program);
    QByteArray pulses(6000, char(9));
    auto appendBit = [&](bool high) {
      pulses.append(high ? 4 : 2, high ? char(9) : char(18));
    };
    for (unsigned char byte : contents) {
      appendBit(false);
      for (int bit = 0; bit < 8; ++bit)
        appendBit(byte & (1 << bit));
      appendBit(true);
    }
    pulses.append(1200, char(9));
    pulses += QByteArray(1, '\0') + le(4410, 4);

    QByteArray cswHeader(0x34, '\0');
    cswHeader.replace(0, 22, "Compressed Square Wave");
    cswHeader[0x16] = 0x1a;
    cswHeader[0x17] = 2;
    cswHeader.replace(0x19, 4, le(44100, 4));
    cswHeader.replace(0x1d, 4, le(pulses.size() - 4, 4));
    auto writeImage = [&](const QString &file, const QByteArray &bytes) {
      QFile output(file);
      return output.open(QIODevice::WriteOnly) &&
             output.write(bytes) == bytes.size() && output.flush();
    };
    const auto rlePath = QDir(folder).filePath("test.csw");
    cswHeader[0x21] = 1;
    if (!writeImage(rlePath, cswHeader + pulses) ||
        !tape.Load(rlePath, error) || SerialTapeIsUef() || TapeMap.empty() ||
        TapeMap.front().desc.find("TEST") == std::string::npos) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "CSW tape map failed: %s",
                   qPrintable(error));
      return false;
    }
    const auto badCsw = QDir(folder).filePath("broken.csw");
    if (!writeImage(badCsw, cswHeader + pulses.chopped(1)) ||
        tape.Load(badCsw, error) || QFile::decodeName(TapeFileName) != rlePath)
      return false;

    QByteArray v1Header = cswHeader.left(0x20);
    v1Header[0x17] = 1;
    v1Header[0x18] = 1;
    v1Header.replace(0x19, 2, le(44100, 2));
    v1Header[0x1b] = 1;
    v1Header.replace(0x1c, 4, QByteArray(4, '\0'));
    const auto v1Path = QDir(folder).filePath("legacy.csw");
    if (!writeImage(v1Path, v1Header + pulses) || !tape.Load(v1Path, error) ||
        TapeMap.empty() ||
        TapeMap.front().desc.find("TEST") == std::string::npos)
      return false;

    QByteArray packed(pulses.size() + 128, '\0');
    z_stream stream{};
    if (deflateInit(&stream, Z_DEFAULT_COMPRESSION) != Z_OK)
      return false;
    stream.next_in = reinterpret_cast<unsigned char *>(pulses.data());
    stream.avail_in = pulses.size();
    stream.next_out = reinterpret_cast<unsigned char *>(packed.data());
    stream.avail_out = packed.size();
    const auto packedResult = deflate(&stream, Z_FINISH);
    packed.resize(stream.total_out);
    deflateEnd(&stream);
    if (packedResult != Z_STREAM_END)
      return false;
    const auto zRlePath = QDir(folder).filePath("compressed.csw");
    cswHeader[0x21] = 2;
    ResetMachine();
    for (const unsigned boot = host.frames + 250;
         host.frames < boot && !host.failed;)
      RunMachineBatch(host);
    if (!writeImage(zRlePath, cswHeader + packed) ||
        !tape.Load(zRlePath, error) || TapeMap.empty() ||
        TapeMap.front().desc.find("TEST") == std::string::npos || !runGuest())
      return false;
    SerialEjectTape();
    ResetMachine();
    for (const unsigned boot = host.frames + 250;
         host.frames < boot && !host.failed;)
      RunMachineBatch(host);
    SerialNewTape();
    SerialRecordTape();
    const unsigned char saveCommand[] = {
        0xa2, 0x20, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "TAPE"
        0xa2, 0x28, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "SAVE TEST 6000 6006"
        0xa9, 0x5a, 0x8d, 0x00, 0x70, 0x4c, 0x13, 0x50,
    };
    constexpr char saveText[] = "SAVE TEST 6000 6006\r";
    std::memcpy(WholeRam + 0x5000, saveCommand, sizeof saveCommand);
    std::memcpy(WholeRam + 0x5020, "TAPE\r", 5);
    std::memcpy(WholeRam + 0x5028, saveText, sizeof saveText);
    std::memcpy(WholeRam + 0x6000, program.constData(), program.size());
    WholeRam[0x7000] = 0;
    ProgramCounter = 0x5000;
    // MOS asks the operator to start the recorder and press Return.
    for (int i = 0; i < 25 && !host.failed; ++i)
      RunMachineBatch(host);
    BeebKeyDown(4, 9);
    for (int i = 0; i < 10 && !host.failed; ++i)
      RunMachineBatch(host);
    BeebKeyUp(4, 9);
    for (int i = 0; i < 2200 && !host.failed && WholeRam[0x7000] != 0x5a; ++i)
      RunMachineBatch(host);
    if (WholeRam[0x7000] != 0x5a || !SerialTapeIsModified()) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "BBC MOS cassette SAVE failed at PC %04x", ProgramCounter);
      for (int line = 0; line < CRTC_VerticalDisplayed; ++line) {
        char text[256];
        VideoGetText(text, line);
        if (text[0])
          SDL_Log("%s", text);
      }
      return false;
    }
    const QDir dir(folder);
    const auto recordingPath = dir.filePath("recorded.uef");
    if (tape.SaveRecording(dir.filePath("missing/recorded.uef"), error) ||
        !SerialTapeIsModified() || !tape.SaveRecording(recordingPath, error) ||
        SerialTapeIsModified()) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "Could not save recording: %s",
                   qPrintable(error));
      return false;
    }
    ResetMachine();
    for (const unsigned boot = host.frames + 250;
         host.frames < boot && !host.failed;)
      RunMachineBatch(host);
    error.clear();
    if (!tape.Load(recordingPath, error) ||
        std::none_of(TapeMap.begin(), TapeMap.end(),
                     [](const TapeMapEntry &entry) {
                       return entry.desc.find("TEST") != std::string::npos;
                     }) ||
        !runGuest()) {
      for (const auto &entry : TapeMap)
        SDL_Log("Recorded block %s", entry.desc.c_str());
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "Could not reload recorded tape: %s", qPrintable(error));
      return false;
    }
    SerialEjectTape();
    tape.Refresh();
    SDL_Log("BBC MOS loaded the expected program through the cassette ACIA");
    return SerialGetTapeState() == SerialTapeState::NoTape;
  }

  // Exercise floppy controller selection and image mounting.
  bool TestDiscs(const QString &folder) {
    const QDir dir(folder);
    const auto single = dir.filePath("new.ssd");
    const auto dual = dir.filePath("new.dsd");
    if (!CreateDiscImage(host, single, 0).isEmpty() ||
        !IsMountedDiscWritable(0) ||
        !CreateDiscImage(host, dual, 1).isEmpty() || !IsMountedDiscWritable(1))
      return false;

    QFile image(dual);
    if (!image.open(QIODevice::ReadOnly))
      return false;
    const auto blank = image.readAll();
    image.close();
    if (blank.size() != 12 * 256 || blank[262] != 3 ||
        static_cast<quint8>(blank[263]) != 0x20 || blank[11 * 256 + 6] != 3 ||
        static_cast<quint8>(blank[11 * 256 + 7]) != 0x20)
      return false;
    if (CreateDiscImage(host, dual, 0).isEmpty() ||
        !IsDiscMountedInDrive(single, 0) ||
        !SetDiscWriteProtection(1, true).isEmpty() || IsMountedDiscWritable(1))
      return false;
    UpdateDrive(1);
    if (!protect[1]->isChecked())
      return false;
    protect[1]->trigger();
    if (!IsMountedDiscWritable(1) || protect[1]->isChecked())
      return false;

    ResetMachine();
    for (const auto until = host.frames + 250;
         host.frames < until && !host.failed;)
      RunMachineBatch(host);

    const unsigned char commands[] = {
        0xa2, 0x20, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "DISC"
        0xa2, 0x28, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "SAVE :0.TEST ..."
        0xa2, 0x48, 0xa0, 0x50, 0x20, 0xf7, 0xff, // OSCLI "SAVE :3.TEST ..."
        0xa9, 0x5a, 0x8d, 0x00, 0x70, 0x4c, 0x1a, 0x50,
    };
    constexpr char save0[] = "SAVE :0.TEST 6000 6006\r";
    constexpr char save3[] = "SAVE :3.TEST 6000 6006\r";
    const QByteArray payload("\xa9\xa7\x8d\x00\x70\x60", 6);
    std::copy(std::begin(commands), std::end(commands), WholeRam + 0x5000);
    std::memcpy(WholeRam + 0x5020, "DISC\r", 5);
    std::memcpy(WholeRam + 0x5028, save0, sizeof(save0) - 1);
    std::memcpy(WholeRam + 0x5048, save3, sizeof(save3) - 1);
    std::memcpy(WholeRam + 0x6000, payload.constData(), payload.size());
    WholeRam[0x7000] = 0;
    ProgramCounter = 0x5000;
    for (int i = 0; i < 1600 && !host.failed && WholeRam[0x7000] != 0x5a; ++i)
      RunMachineBatch(host);
    if (WholeRam[0x7000] != 0x5a) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                   "BBC DFS save failed at PC %04x", ProgramCounter);
      return false;
    }

    auto verify = [&](const QString &path, int headOffset) {
      QFile disk(path);
      if (!disk.open(QIODevice::ReadOnly))
        return false;
      const auto bytes = disk.readAll();
      const auto catalogue = bytes.mid(headOffset, 512);
      return catalogue.size() == 512 && catalogue.mid(8, 4) == "TEST" &&
             catalogue[261] == 8 &&
             bytes.mid(headOffset + 2 * 256, payload.size()) == payload;
    };
    if (!verify(single, 0) || !verify(dual, 10 * 256))
      return false;
    SDL_Log("BBC DFS saved program bytes to both the SSD and the second side "
            "of the DSD");
    if (!TestDiscTransfers(folder, dual))
      return false;
    if (!EjectDisc(0) || !EjectDisc(1))
      return false;

    const auto model = MachineType;
    MachineType = Model::BPlus;
    ResetFloppyController();
    const auto wdFolder = dir.filePath("wd1770");
    const auto wdImage = QDir(wdFolder).filePath("new.dsd");
    const auto adfsImage = QDir(wdFolder).filePath("new.adl");
    const bool passed = QDir().mkpath(wdFolder) &&
                        CreateDiscImage(host, wdImage, 1).isEmpty() &&
                        TestDiscTransfers(wdFolder, wdImage, 1) &&
                        CreateDiscImage(host, adfsImage, 0, 160).isEmpty() &&
                        DiscInfo[0].Type == DiscType::ADFS &&
                        IsMountedDiscWritable(0) &&
                        !CreateDiscImage(host, adfsImage, 1, 160).isEmpty() &&
                        IsDiscMountedInDrive(wdImage, 1);
    const bool ejectedFirst = EjectDisc(0);
    const bool ejected = EjectDisc(1) && ejectedFirst;
    MachineType = model;
    ResetFloppyController();
    return passed && ejected;
  }

  // Exercise DFS file import and export through the frontend.
  bool TestDiscTransfers(const QString &folder, const QString &image,
                         int expectedFiles = 2) {
    const QDir dir(folder);
    const auto hostFile = dir.filePath("HOST");
    const auto metadata = hostFile + ".inf";
    QByteArray payload;
    for (int i = 0; i < 2300; ++i)
      payload.append(char(i % 251));
    auto write = [](const QString &path, const QByteArray &data) {
      QFile file(path);
      return file.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
             file.write(data) == data.size() && file.flush();
    };
    auto read = [](const QString &path) {
      QFile file(path);
      return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    };
    if (!write(hostFile, payload) ||
        !write(metadata, "$.HOST FF1900 FF8023 0008FC\n"))
      return false;
    const auto before = read(image);
    if (ImportDFSFiles(host, 3, {hostFile, dir.filePath("missing")})
            .isEmpty() ||
        read(image) != before || !IsMountedDiscWritable(1))
      return false;
    const auto importError = ImportDFSFiles(host, 3, {hostFile, metadata});
    if (!importError.isEmpty()) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "DFS import test: %s",
                   qPrintable(importError));
      return false;
    }
    if (!SetDiscWriteProtection(1, true).isEmpty() ||
        ImportDFSFiles(host, 3, {hostFile}).isEmpty())
      return false;
    DFS_DISC_CATALOGUE catalogue{};
    if (!ReadDFSCatalogue(3, catalogue).isEmpty() ||
        catalogue.numFiles != expectedFiles)
      return false;
    int imported = -1;
    for (int i = 0; i < catalogue.numFiles; ++i) {
      if (std::strcmp(catalogue.fileAttrs[i].filename, "HOST") == 0)
        imported = i;
    }
    const auto output = dir.filePath("exports");
    if (imported < 0 || !QDir().mkpath(output) ||
        !ExportDFSFiles(3, catalogue, {imported}, output).isEmpty())
      return false;
    const auto exported = QDir(output).filePath("$.HOST");
    const auto inf = read(exported + ".inf");
    if (read(exported) != payload || !inf.contains("FF1900 FF8023 0008FC") ||
        ExportDFSFiles(3, catalogue, {imported}, output).isEmpty() ||
        read(exported) != payload)
      return false;
    SDL_Log("DFS import and export round-tripped data and INF attributes on "
            "the second DSD side");
    return true;
  }

  // Limit each timer tick so emulation cannot monopolise the Qt event loop.
  void Tick() {
    const auto now = timing.nsecsElapsed();
    if (bootDisplay.Active() && now >= bootSkipDeadline)
      RevealBootScreen();
    const bool peripheralActive =
        (breakoutDialog && breakoutDialog->isActiveWindow()) ||
        (debuggerDialog && debuggerDialog->isActiveWindow());
    UpdateJoysticks(isActiveWindow() && !QApplication::activeModalWidget());
    if (paused || QApplication::activeModalWidget() ||
        (freezeInactive && !isActiveWindow() && !peripheralActive)) {
      deadline = now;
      UpdateTitleRate();
      return;
    }
    if (now - deadline > 50'000'000)
      deadline = now;
    const auto end = now + 4'000'000;
    while (!host.failed && timing.nsecsElapsed() < end &&
           (!speed || deadline <= now)) {
      FeedPaste();
      const bool debugging = debuggerDialog && debuggerDialog->isVisible();
      const auto check = [](void *context) {
        return static_cast<Window *>(context)->DebuggerShouldStop();
      };
      const auto start = TotalCycles;
      if (debugging && debuggerParasite->isChecked()) {
        const auto checkParasite = [this] {
          if (parasiteBreakpointHit)
            return true;
          if (std::exchange(skipParasiteAddress, -1) == DebugParasitePC())
            return false;
          return parasiteBreakpointHit = ParasiteShouldStop();
        };
        if (DebugUsesArm()) {
          if (debuggerBreakpointsEnabled->isChecked() &&
              !ArmBreakpoints().empty())
            ArmTubeStopCheck = checkParasite;
        } else if (DebugUsesZ80())
          Z80StopCheck = checkParasite;
        else if (TubeType == TubeDevice::Acorn65C02)
          Tube65C02StopCheck = checkParasite;
      }
      if (debugging && skipBreakpointOnce && DebuggerShouldStop())
        Exec6502Instruction(1);
      skipBreakpointOnce = false;
      RunMachineBatch(host, debugging ? +check : nullptr, this);
      Tube65C02StopCheck = {};
      Z80StopCheck = {};
      ArmTubeStopCheck = {};
      const auto cycles = TotalCycles >= start
                              ? TotalCycles - start
                              : TotalCycles + CycleCountWrap - start;
      measuredCycles += cycles;
      if (speed)
        deadline += static_cast<qint64>(cycles * 500.0 / speed);
      if (debugging && DebuggerShouldStop()) {
        debuggerDeviceBreak = false;
        stepOverAddress = -1;
        pausedAtBreakpoint = !parasiteBreakpointHit;
        pauseAction->setChecked(true);
        if (parasiteBreakpointHit) {
          skipParasiteAddress = DebugParasitePC();
          parasiteBreakpointHit = false;
          DebugPrintSelectedRegisters();
        } else {
          DebugPrintRegisters();
        }
        break;
      }
    }
    if (!SerialPortEnabled && serialSwitch->isChecked()) {
      UpdateSerialMenus();
      statusBar()->showMessage(
          tr("RS423 disconnected: %1")
              .arg(QString::fromLocal8Bit(SerialErrorMessage())),
          6000);
    }
    if (!PrinterEnabled && printerSwitch->isChecked()) {
      UpdatePrinterMenus();
      statusBar()->showMessage(
          tr("Printer output stopped after a write error."), 5000);
    }
    if (host.failed)
      QApplication::exit(1);
    UpdateTitleRate();
  }

protected:
  // Accept a drag when it carries a supported local media image.
  void dragEnterEvent(QDragEnterEvent *event) override {
    if (event->possibleActions().testFlag(Qt::CopyAction) &&
        !DroppedMediaPath(*event->mimeData()).isEmpty()) {
      event->setDropAction(Qt::CopyAction);
      event->accept();
    } else {
      event->ignore();
    }
  }

  // Ask where to put a dropped disc or ROM, and open tapes directly.
  void dropEvent(QDropEvent *event) override {
    const auto path = DroppedMediaPath(*event->mimeData());
    event->ignore();
    if (path.isEmpty() || !event->possibleActions().testFlag(Qt::CopyAction))
      return;

    const auto name = QFileInfo(path).fileName();
    const auto type = MediaTypeForPath(path);
    QString error;
    QString result;
    bool opened = false;
    if (IsDroppedRom(path)) {
      const int bank = AssignDroppedRom(path, error);
      opened = bank >= 0;
      if (opened)
        result = tr("ROM %1 loaded into slot %2.").arg(name).arg(bank);
    } else if (type == MediaType::Disc) {
      if (MachineType == Model::MasterET) {
        error = tr("The BBC Master ET has no floppy drive.");
      } else {
        const QStringList drives{tr("Drive 0"), tr("Drive 1")};
        const bool boot = event->modifiers().testFlag(Qt::ControlModifier);
        const int preferred = !boot && event->modifiers().testFlag(Qt::ShiftModifier) ? 1 : 0;
        bool confirmed = false;
        const auto choice = QInputDialog::getItem(
            this, tr("Mount Disc"), tr("Choose a drive for %1").arg(name),
            drives, preferred, false, &confirmed);
        if (!confirmed) return;
        const int drive = drives.indexOf(choice);
        if (drive < 0) return;
        opened = OpenMedia(path, drive, boot && drive == 0, error);
        if (opened)
          result = tr("Disc %1 mounted in drive %2.").arg(name).arg(drive);
      }
    } else {
      opened = OpenMedia(path, 0, false, error);
      if (opened && type == MediaType::Tape)
        result = tr("Tape %1 loaded.").arg(name);
    }
    if (opened) {
      event->setDropAction(Qt::CopyAction);
      event->accept();
      if (!result.isEmpty()) {
        QMessageBox message(QMessageBox::Information, tr("Open Media"), result,
                            QMessageBox::Ok, this);
        message.setTextFormat(Qt::PlainText);
        message.exec();
      }
    } else if (!error.isEmpty()) {
      QMessageBox message(QMessageBox::Warning, tr("Open Media"), error,
                          QMessageBox::Ok, this);
      message.setTextFormat(Qt::PlainText);
      message.exec();
    }
    screen->setFocus();
  }

  // Keep the hardware tooltip visible while its icon is hovered.
  bool eventFilter(QObject *object, QEvent *event) override {
    if (hardwareIndicator && object == hardwareIndicator) {
      if (event->type() == QEvent::ToolTip) {
        const auto *help = static_cast<QHelpEvent *>(event);
        auto details = HardwareSummary();
        for (auto &line : details)
          line = line.toHtmlEscaped();
        const auto tooltip = QStringLiteral("<b>%1</b><br>%2")
                                 .arg(tr("Hardware Summary").toHtmlEscaped(),
                                      details.join(QStringLiteral("<br>")));
        QToolTip::showText(help->globalPos(), tooltip,
                          hardwareIndicator, hardwareIndicator->rect(),
                          std::numeric_limits<int>::max());
        return true;
      }
      if (event->type() == QEvent::Leave || event->type() == QEvent::Hide)
        QToolTip::hideText();
    }
    return QMainWindow::eventFilter(object, event);
  }

  // Paint the custom outline around the main window.
  void paintEvent(QPaintEvent *event) override {
    QMainWindow::paintEvent(event);
    if (!MintWindowOutlineEnabled || MintWindowOutlineWidth <= 0 ||
        isMaximized() || isFullScreen())
      return;

    // Fill up to the actual mask, then smooth the inner edge of the outline.
    const auto bounds = QRectF(rect());
    QPainterPath border;
    border.setFillRule(Qt::OddEvenFill);
    border.addRect(bounds);
    border.addPath(MintWindowShape(bounds, MintWindowOutlineWidth));

    QPainter painter(this);
    const auto clip = mask();
    if (!clip.isEmpty())
      painter.setClipRegion(clip, Qt::IntersectClip);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.fillPath(border, QColor(MintWindowOutlineColour));
  }

  // Refresh the custom window controls after a window state change.
  void changeEvent(QEvent *event) override {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange && titleBar) {
      const int border =
          isMaximized() || isFullScreen() ? 0 : MintWindowBorderWidth;
      setContentsMargins(border, border, border, border);
      unsetCursor();
      titleBar->RefreshWindowState();
      update();
    }
  }

  // Start a system resize when the user presses the window border.
  void mousePressEvent(QMouseEvent *event) override {
    const auto edges = ResizeEdges(event->position().toPoint());
    if (event->button() == Qt::LeftButton && edges && windowHandle() &&
        windowHandle()->startSystemResize(edges)) {
      event->accept();
      return;
    }
    QMainWindow::mousePressEvent(event);
  }

  // Handle window-level events that affect the custom frame and input.
  bool event(QEvent *event) override {
    if (event->type() == QEvent::HoverMove) {
      const auto edges =
          ResizeEdges(static_cast<QHoverEvent *>(event)->position().toPoint());
      const bool horizontal =
          edges.testFlag(Qt::LeftEdge) || edges.testFlag(Qt::RightEdge);
      const bool vertical =
          edges.testFlag(Qt::TopEdge) || edges.testFlag(Qt::BottomEdge);
      if (horizontal && vertical) {
        const bool firstDiagonal =
            edges.testFlag(Qt::LeftEdge) == edges.testFlag(Qt::TopEdge);
        setCursor(firstDiagonal ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
      } else if (horizontal)
        setCursor(Qt::SizeHorCursor);
      else if (vertical)
        setCursor(Qt::SizeVerCursor);
      else
        unsetCursor();
    } else if (event->type() == QEvent::HoverLeave) {
      unsetCursor();
    }
    return QMainWindow::event(event);
  }

  // Resolve pending work and save preferences before closing the window.
  void closeEvent(QCloseEvent *event) override {
    if (videoOutput) {
      TraceShutdown("waiting for video capture to finish");
      closeAfterVideo = true;
      EndVideoCapture();
      event->ignore();
      return;
    }
    if (tape.ConfirmReplace()) {
      PublishPrinterClipboard();
      if (preferencesEnabled)
        SavePreferences(false);
      QMainWindow::closeEvent(event);
      if (event->isAccepted()) {
        TraceShutdown("main window closed");
        // Modeless tool windows can keep Qt's implicit quit from firing.
        QTimer::singleShot(0, qApp, [] { QCoreApplication::exit(0); });
      }
    } else {
      event->ignore();
    }
  }

private:
  // Find the window edges within the resize border at this pointer position.
  Qt::Edges ResizeEdges(QPoint point) const {
    if (isMaximized() || isFullScreen())
      return {};
    Qt::Edges edges;
    if (point.x() < MintWindowBorderWidth)
      edges |= Qt::LeftEdge;
    else if (point.x() >= width() - MintWindowBorderWidth)
      edges |= Qt::RightEdge;
    if (point.y() < MintWindowBorderWidth)
      edges |= Qt::TopEdge;
    else if (point.y() >= height() - MintWindowBorderWidth)
      edges |= Qt::BottomEdge;
    return edges;
  }

  // Connect an existing BeebEm command ID to its Qt action handler.
  template <class Callback>
  void Bind(QtMenus &menus, const char *id, Callback callback) {
    connect(menus.Action(id), &QAction::triggered, this, callback);
  }

  // Wire a checkable action to the option it controls.
  template <class Callback>
  QAction *Toggle(QtMenus &menus, const char *id, bool checked,
                  Callback callback) {
    auto *action = menus.Action(id);
    action->setCheckable(true);
    action->setChecked(checked);
    connect(action, &QAction::toggled, this, callback);
    return action;
  }

  // Add a menu choice to an exclusive group and attach its handler.
  template <class Callback>
  void Choice(QtMenus &menus, QActionGroup &group, const char *id, bool checked,
              Callback callback) {
    auto *action = menus.Action(id);
    group.addAction(action);
    action->setCheckable(true);
    action->setChecked(checked);
    connect(action, &QAction::triggered, this, callback);
  }

  // Restore frame presentation and audio after the startup display is hidden.
  bool RevealBootScreen() {
    if (!bootDisplay.Reveal())
      return false;
    SetBootPlaybackMuted(false);
    screen->SetBootScreenHidden(false);
    return true;
  }

  // Inspect guest output to decide when to reveal the Shift-Boot screen.
  bool ObserveDiscBootFrame(const unsigned *pixels, int width, int height,
                            std::vector<int> &hiddenRows) {
    if (!bootDisplay.Active() && bootBannerText.empty())
      return false;
    bool revealed = false;
    if (host.FrameIsTeletext()) {
      bool bootError = false;
      std::string output;
      std::vector<std::pair<int, std::string>> startupRows;
      for (int row = 0; row < CRTC_VerticalDisplayed; ++row) {
        char text[256]{};
        VideoGetText(text, row);
        std::string_view line(text);
        const auto first = line.find_first_not_of(' ');
        if (first == std::string_view::npos)
          continue;
        line = line.substr(first, line.find_last_not_of(' ') - first + 1);
        if (!bootDisplay.Active()) {
          if (std::find(bootBannerText.begin(), bootBannerText.end(), line) !=
              bootBannerText.end())
            hiddenRows.push_back(row);
          continue;
        }
        if (line == ">" || line == "*")
          continue;
        if (line.front() == '>' || DiscBootDisplay::IsStartupText(line))
          startupRows.emplace_back(row, line);
        else {
          bootError |= DiscBootDisplay::IsBootError(line);
          output.append(line);
          output.push_back('\n');
        }
      }
      if (bootDisplay.Active()) {
        if (host.m_ShiftBooted && !bootError)
          output.clear();
        revealed = bootDisplay.ObserveTeletext(std::move(output));
        // A disc can print into Mode 7 without clearing the MOS banner.
        // Hide the exact startup rows until the guest overwrites or scrolls
        // them away.
        if (revealed) {
          for (auto &[row, text] : startupRows) {
            hiddenRows.push_back(row);
            bootBannerText.push_back(std::move(text));
          }
        }
      } else if (hiddenRows.empty()) {
        bootBannerText.clear();
      }
    } else {
      bootBannerText.clear();
      if (!bootDisplay.Active())
        return false;
      bool output = false;
      if (!host.m_ShiftBooted) {
        for (int y = 0; y < height && !output; ++y) {
          const auto row = pixels + y * BEEBEM_BITMAP_WIDTH;
          output = std::any_of(row, row + width, [](unsigned pixel) {
            return (pixel & 0xffffff) != 0;
          });
        }
      }
      revealed = bootDisplay.ObserveGraphics(output);
    }
    return revealed;
  }

  // Reset the host and selected devices, optionally holding Shift for disc boot.
  void ResetMachine(bool shiftBoot = false, bool reloadRoms = false) {
    skipParasiteAddress = -1;
    stepOverAddress = -1;
    RevealBootScreen();
    bootBannerText.clear();
    previousStrykerCyanSky = false;
    CancelPaste();
    keyboard.Release();
    RefreshSpeech(false, true);
    StopHostSpeech();
    host.m_ShiftBooted = shiftBoot;
    BeebMemInit(reloadRoms, shiftBoot);
    RefreshWritableRomActions();
    Init6502Core();
    if (TubeType == TubeDevice::Acorn65C02)
      Init65C02Core();
    else if (TubeType == TubeDevice::TorchZ80)
      InitTorchTube();
    else if (TubeType == TubeDevice::Master512CoPro) {
      R1Status = 0;
      ResetTube();
      master512CoPro.Reset();
    } else if (TubeType == TubeDevice::AcornArm ||
               TubeType == TubeDevice::SprowArm) {
      ResetArmTube(true);
    } else if (TubeType == TubeDevice::AcornZ80) {
      Z80Init();
      R1Status = 0;
      ResetTube();
    }
    SysVIAReset();
    UserVIAReset();
    if (MachineType == Model::IntegraB)
      IntegraBRTCReset();
    RTCChipEnable(false);
    RTCInit();
    ResetEconet();
    TeletextInit();
    SyncHardDriveForModel();
    SCSIReset();
    IDEReset();
    ResetFloppyController();
    VideoInit();
    SerialReset();
    tape.Refresh();
    SoundChipReset();
    Music5000Reset();
    if (Music5000Enabled)
      Music5000Init();
    SwitchOnSound();
    if (shiftBoot)
      BeebKeyDown(0, 0);
  }

  // Choose where to write printer output on the host.
  bool ChoosePrinterFile() {
    QFileDialog chooser(this, tr("Append Printer Output to File"), printerPath,
                        tr("All files (*)"));
    chooser.setAcceptMode(QFileDialog::AcceptSave);
    chooser.setOption(QFileDialog::DontConfirmOverwrite);
    if (chooser.exec() != QDialog::Accepted)
      return false;
    printerPath = chooser.selectedFiles().front();
    printerFile->setChecked(true);
    return true;
  }

  // Refresh the printer actions after changing the output destination.
  void UpdatePrinterMenus() {
    printerSwitch->setChecked(PrinterEnabled);
    printerFile->setEnabled(!PrinterEnabled);
    printerClipboard->setEnabled(!PrinterEnabled);
  }

  // Copy buffered printer output to the system clipboard.
  void PublishPrinterClipboard() {
    printerTimer.stop();
    if (!printerClipboardDirty)
      return;
    auto output = QString::fromLatin1(printerBuffer);
    if (printerTranslate->isChecked()) {
      output.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
      output.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    }
    QApplication::clipboard()->setText(output);
    printerClipboardDirty = false;
  }

  // Refresh serial actions to reflect the active connection.
  void UpdateSerialMenus() {
    serialSwitch->setChecked(SerialPortEnabled);
    serialDestination->setEnabled(!SerialPortEnabled);
  }

  // Identify serial destinations that use a TCP connection.
  static bool IsTcpSerialDestination(const QUrl &url) {
    return url.isValid() &&
           (url.scheme() == QStringLiteral("tcp") ||
            url.scheme() == QStringLiteral("ip232")) &&
           !url.host().isEmpty() && url.port() > 0 && url.path().isEmpty() &&
           url.userInfo().isEmpty() && !url.hasQuery() && !url.hasFragment();
  }

  // Prompt for a host serial device or network destination.
  bool ChooseSerialDevice() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Select RS423 Destination"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *label = new QLabel(tr("&Serial device or TCP address:"), &dialog);
    auto *devices = new QComboBox(&dialog);
    devices->setEditable(true);
    devices->setInsertPolicy(QComboBox::NoInsert);
    devices->setMinimumContentsLength(35);
    label->setBuddy(devices);
    layout->addWidget(label);
    layout->addWidget(devices);

    const QDir byId("/dev/serial/by-id");
    for (const auto &entry :
         byId.entryList(QDir::System | QDir::Files | QDir::NoDotAndDotDot))
      devices->addItem(byId.filePath(entry));
    const QDir dev("/dev");
    for (const auto &entry :
         dev.entryList({"ttyUSB*", "ttyACM*", "ttyS*", "ttyAMA*"},
                       QDir::System | QDir::Files))
      devices->addItem(dev.filePath(entry));
    devices->setEditText(serialPath);
    devices->lineEdit()->setPlaceholderText(
        tr("/dev/ttyUSB0, tcp://host:port, or ip232://host:port"));
    auto *flow = new QCheckBox(tr("Hardware flow control (RTS/CTS)"), &dialog);
    flow->setChecked(serialHardwareFlow);
    flow->setEnabled(
        !IsTcpSerialDestination(QUrl(serialPath, QUrl::StrictMode)));
    connect(devices, &QComboBox::editTextChanged, &dialog,
            [flow](const QString &value) {
              flow->setEnabled(!IsTcpSerialDestination(
                  QUrl(value.trimmed(), QUrl::StrictMode)));
            });
    layout->addWidget(flow);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    while (dialog.exec() == QDialog::Accepted) {
      const auto path = devices->currentText().trimmed();
      if ((QDir::isAbsolutePath(path) && QFileInfo::exists(path)) ||
          IsTcpSerialDestination(QUrl(path, QUrl::StrictMode))) {
        serialPath = path;
        serialHardwareFlow = flow->isChecked();
        SerialSetHardwareFlowControl(serialHardwareFlow);
        return true;
      }
      QMessageBox::warning(
          &dialog, tr("RS423"),
          tr("Enter a device path, tcp://host:port, or ip232://host:port."));
    }
    return false;
  }

  // Bind the serial connection and routing actions.
  void SetupSerialMenus(QtMenus &menus) {
    serialDestination = menus.Action("IDM_SELECT_SERIAL_DESTINATION");
    connect(serialDestination, &QAction::triggered, this,
            [this] { ChooseSerialDevice(); });

    serialSwitch = menus.Action("IDM_SERIAL");
    serialSwitch->setCheckable(true);
    connect(serialSwitch, &QAction::triggered, this, [this](bool on) {
      if (on) {
        if (!serialPath.isEmpty() || ChooseSerialDevice()) {
          const QUrl url(serialPath, QUrl::StrictMode);
          const bool connected =
              IsTcpSerialDestination(url)
                  ? SerialInitTcp(url.host().toUtf8().constData(),
                                  static_cast<unsigned>(url.port()),
                                  url.scheme() == QStringLiteral("ip232"))
                  : SerialInit(QFile::encodeName(serialPath).constData());
          if (!connected)
            QMessageBox::warning(this, tr("RS423"),
                                 QString::fromLocal8Bit(SerialErrorMessage()));
        }
      } else {
        SerialClose();
      }
      UpdateSerialMenus();
    });
    UpdateSerialMenus();
  }

  // Bind the printer destinations and output controls.
  void SetupPrinterMenus(QtMenus &menus) {
    printerFile = menus.Action("IDM_PRINTER_FILE");
    printerClipboard = menus.Action("IDM_PRINTER_CLIPBOARD");
    auto *destinations = new QActionGroup(this);
    for (auto *action : {printerFile, printerClipboard}) {
      destinations->addAction(action);
      action->setCheckable(true);
    }
    printerClipboard->setChecked(true);
    // Restore the previous destination if the chooser is cancelled.
    connect(printerFile, &QAction::triggered, this, [this] {
      if (!ChoosePrinterFile()) {
        (printerUseFile ? printerFile : printerClipboard)->setChecked(true);
      } else {
        printerUseFile = true;
      }
    });
    connect(printerClipboard, &QAction::triggered, this,
            [this] { printerUseFile = false; });
    printerTranslate = menus.Action("IDM_TRANSLATE_CRLF");
    printerTranslate->setCheckable(true);
    printerTranslate->setChecked(true);
    printerSwitch = menus.Action("IDM_PRINTERONOFF");
    printerSwitch->setCheckable(true);
    connect(printerSwitch, &QAction::triggered, this, [this](bool enabled) {
      if (!enabled) {
        PublishPrinterClipboard();
        PrinterDisable();
      } else if (printerClipboard->isChecked()) {
        printerBuffer.clear();
        PrinterEnable(nullptr);
      } else if (!PrinterEnable(QFile::encodeName(printerPath).constData())) {
        QMessageBox::warning(
            this, tr("Printer"),
            tr("Could not open %1 for appending.").arg(printerPath));
      }
      UpdatePrinterMenus();
    });
    printerTimer.setSingleShot(true);
    printerTimer.setInterval(1000);
    connect(&printerTimer, &QTimer::timeout, this,
            &Window::PublishPrinterClipboard);
    host.printerOutput = [this](unsigned char value) {
      printerBuffer.append(static_cast<char>(value));
      printerClipboardDirty = true;
      printerTimer.start();
    };
  }

  // Prompt for host joystick sources and fire-button mappings.
  void ConfigureJoysticks() {
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    const bool sdlReady =
        (SDL_WasInit(SDL_INIT_JOYSTICK) & SDL_INIT_JOYSTICK) ||
        SDL_InitSubSystem(SDL_INIT_JOYSTICK);
    if (sdlReady)
      SDL_SetJoystickEventsEnabled(false);
    int count = 0;
    auto *devices = sdlReady ? SDL_GetJoysticks(&count) : nullptr;

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Configure Joysticks"));
    auto *layout = new QGridLayout(&dialog);
    std::array<QComboBox *, 2> sources{};
    std::array<QComboBox *, 2> fireButtons{};
    layout->addWidget(new QLabel(tr("Input"), &dialog), 0, 1);
    layout->addWidget(new QLabel(tr("Fire button"), &dialog), 0, 2);
    for (int port = 0; port < 2; ++port) {
      auto *label = new QLabel(tr("Joystick %1:").arg(port + 1), &dialog);
      auto *box = sources[port] = new QComboBox(&dialog);
      label->setBuddy(box);
      layout->addWidget(label, port + 1, 0);
      layout->addWidget(box, port + 1, 1);
      auto *fire = fireButtons[port] = new QComboBox(&dialog);
      fire->setAccessibleName(tr("Joystick %1 fire button").arg(port + 1));
      layout->addWidget(fire, port + 1, 2);
      box->addItem(tr("None"), QVariant::fromValue<qint64>(NoJoystick));
      box->addItem(tr("Mouse (analogue)"),
                   QVariant::fromValue<qint64>(AnalogueMouse));
      box->addItem(tr("Mouse (digital)"),
                   QVariant::fromValue<qint64>(DigitalMouse));
      for (int i = 0; devices && i < count; ++i) {
        const auto *name = SDL_GetJoystickNameForID(devices[i]);
        box->addItem(name ? QString::fromUtf8(name)
                          : tr("SDL joystick %1").arg(i + 1),
                     QVariant::fromValue<qint64>(devices[i]));
      }
      const int selected =
          box->findData(QVariant::fromValue(joystickSources[port]));
      box->setCurrentIndex(selected < 0 ? 0 : selected);
      auto updateButtons = [this, box, fire, port] {
        const auto source = box->currentData().toLongLong();
        fire->clear();
        fire->setEnabled(source != NoJoystick);
        if (source < NoJoystick) {
          fire->addItem(tr("Left"), int(Qt::LeftButton));
          fire->addItem(tr("Middle"), int(Qt::MiddleButton));
          fire->addItem(tr("Right"), int(Qt::RightButton));
        } else {
          fire->addItem(tr("Any button"), -1);
          if (source > NoJoystick) {
            JoystickHandle device(
                SDL_OpenJoystick(static_cast<SDL_JoystickID>(source)));
            const int count =
                device ? SDL_GetNumJoystickButtons(device.get()) : 0;
            for (int index = 0; index < count; ++index)
              fire->addItem(tr("Button %1").arg(index + 1), index);
          }
        }
        const int selection = source == joystickSources[port]
                                  ? fire->findData(joystickFireButtons[port])
                                  : -1;
        fire->setCurrentIndex(selection < 0 ? 0 : selection);
      };
      updateButtons();
      connect(box, &QComboBox::currentIndexChanged, &dialog, updateButtons);
    }
    SDL_free(devices);
    auto *guide =
        new QLabel(sdlReady ? tr("A controller uses its first two axes and its "
                                 "first directional hat.")
                            : tr("SDL joystick input is unavailable. Mouse "
                                 "input is available."),
                   &dialog);
    guide->setWordWrap(true);
    layout->addWidget(guide, 3, 0, 1, 3);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons, 4, 0, 1, 3);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
      return;

    std::array<JoystickHandle, 2> opened{};
    for (int port = 0; port < 2; ++port) {
      const auto source = sources[port]->currentData().toLongLong();
      if (source <= 0)
        continue;
      opened[port].reset(SDL_OpenJoystick(static_cast<SDL_JoystickID>(source)));
      if (!opened[port]) {
        QMessageBox::warning(
            this, tr("Configure Joysticks"),
            tr("Could not open %1.").arg(sources[port]->currentText()));
        return;
      }
    }
    for (int port = 0; port < 2; ++port) {
      joystickSources[port] = sources[port]->currentData().toLongLong();
      joysticks[port] = std::move(opened[port]);
      joystickFireButtons[port] = fireButtons[port]->currentData().toInt();
    }
    screen->SetMouseJoystickEnabled(joystickSources[0] < NoJoystick ||
                                    joystickSources[1] < NoJoystick);
    UpdateJoysticks();
    screen->setFocus();
  }

  // Poll the configured host inputs and update guest joystick state.
  void UpdateJoysticks(bool active = true) {
    if (active && (joysticks[0] || joysticks[1]))
      SDL_UpdateJoysticks();
    for (int port = 0; port < 2; ++port) {
      auto *joystick = joysticks[port].get();
      if (joystick && !SDL_JoystickConnected(joystick)) {
        joysticks[port].reset();
        joystickSources[port] = NoJoystick;
        joystick = nullptr;
      }
      int x = 32768;
      int y = 32768;
      bool fire = false;
      if (active && joystick) {
        const int axes = SDL_GetNumJoystickAxes(joystick);
        if (axes > 0)
          x = 32767 - SDL_GetJoystickAxis(joystick, 0);
        if (axes > 1)
          y = 32767 - SDL_GetJoystickAxis(joystick, 1);
        if (SDL_GetNumJoystickHats(joystick) > 0) {
          const auto hat = SDL_GetJoystickHat(joystick, 0);
          if (hat & SDL_HAT_LEFT)
            x = 65535;
          if (hat & SDL_HAT_RIGHT)
            x = 0;
          if (hat & SDL_HAT_UP)
            y = 65535;
          if (hat & SDL_HAT_DOWN)
            y = 0;
        }
        const int buttons = SDL_GetNumJoystickButtons(joystick);
        const int selected = joystickFireButtons[port];
        if (selected >= 0) {
          fire =
              selected < buttons && SDL_GetJoystickButton(joystick, selected);
        } else {
          for (int button = 0; button < buttons && !fire; ++button)
            fire = SDL_GetJoystickButton(joystick, button);
        }
      } else if (active && joystickSources[port] < NoJoystick) {
        const auto position = screen->MouseJoystickPosition(
            joystickSources[port] == DigitalMouse);
        x = position.x();
        y = position.y();
        fire = screen->MouseJoystickFire(
            static_cast<Qt::MouseButton>(joystickFireButtons[port]));
      }
      AtoDChannel[port * 2] = x;
      AtoDChannel[port * 2 + 1] = y;
      SysVIAButton[port] = fire;
    }
  }

  // Bind AMX capture, sensitivity, and mouse configuration actions.
  void SetupAmxMenus(QtMenus &menus, bool smoke,
                     std::optional<bool> launchAmx) {
    const QSettings settings("BeebEmMint", "BeebEmMint");
    if (!smoke) {
      amxPreference = settings.value("amx/enabled", AMXMouseEnabled).toBool();
      AMXLRForMiddle =
          settings.value("amx/leftRightMiddle", AMXLRForMiddle).toBool();
      const int width = settings.value("amx/width", amxMapWidth).toInt();
      if (width == 160 || width == 320 || width == 640)
        amxMapWidth = width;
      const int adjustment =
          settings.value("amx/adjustment", amxPercent).toInt();
      if (adjustment >= -50 && adjustment <= 50 && adjustment % 10 == 0 &&
          (adjustment == 0 || adjustment % 20 != 0))
        amxPercent = adjustment;
    }
    screen->SetAmxEnabled(launchAmx.value_or(amxPreference));
    screen->SetAmxWidth(amxMapWidth);
    screen->SetAmxAdjustment(amxPercent);
    const bool canCapture =
        QApplication::platformName() == QStringLiteral("xcb");
    auto *capture =
        Toggle(menus, "IDM_CAPTUREMOUSE", false, [this](bool enabled) {
          screen->SetAmxCaptureEnabled(enabled);
          if (enabled)
            statusBar()->showMessage(
                tr("Click the BBC display to capture the mouse. Press Esc or "
                   "Ctrl+Alt to release."),
                6000);
        });
    capture->setEnabled(canCapture && AMXMouseEnabled);
    if (!canCapture)
      capture->setToolTip(tr("Mouse capture is available on X11 and XLibre."));
    Toggle(menus, "IDM_AMXONOFF", AMXMouseEnabled,
           [this, capture, canCapture](bool enabled) {
             amxPreference = enabled;
             screen->SetAmxEnabled(enabled);
             capture->setEnabled(enabled && canCapture);
             if (!enabled)
               capture->setChecked(false);
           });
    Toggle(menus, "IDM_AMX_LRFORMIDDLE", AMXLRForMiddle,
           [](bool enabled) { AMXLRForMiddle = enabled; });

    auto *mapping = new QActionGroup(this);
    const char *mapIds[] = {"IDM_AMX_160X256", "IDM_AMX_320X256",
                            "IDM_AMX_640X256"};
    const int widths[] = {160, 320, 640};
    for (int i = 0; i < 3; ++i)
      Choice(menus, *mapping, mapIds[i], widths[i] == amxMapWidth,
             [this, width = widths[i]] {
               amxMapWidth = width;
               screen->SetAmxWidth(width);
             });

    auto *adjustment = new QActionGroup(this);
    adjustment->setExclusionPolicy(
        QActionGroup::ExclusionPolicy::ExclusiveOptional);
    const char *adjustIds[] = {"IDM_AMX_ADJUSTP50", "IDM_AMX_ADJUSTP30",
                               "IDM_AMX_ADJUSTP10", "IDM_AMX_ADJUSTM10",
                               "IDM_AMX_ADJUSTM30", "IDM_AMX_ADJUSTM50"};
    const int percentages[] = {50, 30, 10, -10, -30, -50};
    for (int i = 0; i < 6; ++i)
      Choice(menus, *adjustment, adjustIds[i], percentages[i] == amxPercent,
             [this, percent = percentages[i]](bool checked) {
               amxPercent = checked ? percent : 0;
               screen->SetAmxAdjustment(amxPercent);
             });
  }

  enum class ImportMedia { Rom, Disc, Tape };

  // Resolve a standard subfolder under the active user-data directory.
  QString UserMediaFolder(const char *subfolder) const {
    return QDir(QFile::decodeName(host.userPath.c_str()))
        .filePath(QString::fromLatin1(subfolder));
  }

  // Copy a selected ROM, disc, or tape image into the appropriate user-data folder.
  void ImportMediaImage(ImportMedia type) {
    const bool rom = type == ImportMedia::Rom;
    const bool disc = type == ImportMedia::Disc;
    const auto title = rom ? tr("Import ROM image")
                           : disc ? tr("Import disc image") : tr("Import tape image");
    QDir destination(UserMediaFolder(rom ? "BeebFile" : disc ? "DiscIms" : "Tapes"));
    const auto filter = rom ? tr("ROM images (*.rom *.bin *.ROM *.BIN);;All files (*)")
        : disc ? tr("Disc images (*.ssd *.dsd *.fsd *.adf *.adl *.img *.SSD *.DSD *.FSD *.ADF *.ADL *.IMG)")
               : tr("Tape images (*.uef *.csw *.UEF *.CSW)");
    const auto source = QFileDialog::getOpenFileName(this, title, destination.absolutePath(), filter);
    if (source.isEmpty()) return;

    auto name = QFileInfo(source).fileName();
    if (rom) {
      const auto encoded = QFile::encodeName(source);
      if (!IsReadableRom(destination, encoded.toStdString(), false)) {
        QMessageBox::warning(this, title, tr("Choose a readable ROM image of a supported size."));
        return;
      }
      QStringList models{tr("Shared ROM folder")};
      for (int model = 0; model < MODEL_COUNT; ++model)
        models.append(QString::fromLatin1(GetModelName(static_cast<Model>(model))));

      const auto defaults = DefaultMachineRomConfig();
      int suggested = 0;
      for (int model = 0; model < MODEL_COUNT; ++model) {
        auto path = QFile::decodeName(defaults.GetFileName(static_cast<Model>(model), 0).c_str());
        path.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (QFileInfo(path).fileName().compare(name, Qt::CaseInsensitive) == 0) {
          suggested = model + 1;
          if (model == static_cast<int>(MachineType)) break;
        }
      }
      bool accepted = false;
      const auto model = QInputDialog::getItem(this, title, tr("Copy the ROM to"),
                                              models, suggested, false, &accepted);
      if (!accepted) return;
      const auto index = models.indexOf(model);
      if (index > 0) {
        auto os = QFile::decodeName(defaults.GetFileName(static_cast<Model>(index - 1), 0).c_str());
        os.replace(QLatin1Char('\\'), QLatin1Char('/'));
        if (QFileInfo(os).fileName().compare(name, Qt::CaseInsensitive) == 0) {
          if (!IsReadableRom(destination, encoded.toStdString(), true)) {
            QMessageBox::warning(this, title, tr("The selected model's OS ROM must be 16 KiB."));
            return;
          }
          name = QFileInfo(os).fileName();
        }
        destination = QDir(destination.filePath(QFileInfo(os).path()));
      }
    } else if (MediaTypeForPath(source) != (disc ? MediaType::Disc : MediaType::Tape)) {
      QMessageBox::warning(this, title, disc ? tr("Choose a supported disc image.")
                                             : tr("Choose a supported tape image."));
      return;
    }

    const auto target = destination.filePath(name);
    if (QFileInfo::exists(target) || QFileInfo(target).isSymLink()) {
      QMessageBox::information(this, title, tr("A file already exists at %1.").arg(target));
      return;
    }
    if (!QDir().mkpath(destination.absolutePath()) || !QFile::copy(source, target)) {
      QMessageBox::warning(this, title, tr("Could not copy the image to %1.").arg(target));
      return;
    }
    statusBar()->showMessage(rom ? tr("Imported %1. Assign it in Edit ROM Configuration.").arg(target)
                                 : tr("Imported %1.").arg(target), 8000);
  }

  // Open the active media folders through the desktop file manager.
  void ShowMediaFolders() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Media folders"));
    auto *layout = new QVBoxLayout(&dialog);
    for (const auto &[label, directory] : std::array<std::pair<QString, const char *>, 3>{{
             {tr("Open ROM folder"), "BeebFile"}, {tr("Open disc folder"), "DiscIms"},
             {tr("Open tape folder"), "Tapes"}}}) {
      const auto path = UserMediaFolder(directory);
      auto *button = new QPushButton(label, &dialog);
      button->setToolTip(path);
      layout->addWidget(button);
      connect(button, &QPushButton::clicked, &dialog, [this, path, &dialog] {
        if (!QDir().mkpath(path) || !QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
          QMessageBox::warning(&dialog, tr("Media folders"), tr("Could not open %1.").arg(path));
      });
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
  }

  // Choose where BeebEmMint reads and stores user data.
  void ChooseUserDataFolder() {
    QSettings settings("BeebEmMint", "BeebEmMint");
    const auto current =
        settings
            .value("folders/userData", QFile::decodeName(host.userPath.c_str()))
            .toString();
    const auto path = QFileDialog::getExistingDirectory(
        this, tr("Select User Data Folder"), current);
    if (path.isEmpty())
      return;
    const QDir destination(path);
    const auto error = SeedUserData(QDir(BundledUserData()), destination);
    if (!error.isEmpty()) {
      QMessageBox::warning(this, tr("User Data Folder"), error);
      return;
    }
    const auto selected = destination.canonicalPath();
    settings.setValue("folders/userData", selected);
    settings.sync();
    if (settings.status() != QSettings::NoError) {
      QMessageBox::warning(this, tr("User Data Folder"),
                           tr("Could not save the folder choice."));
      return;
    }
    QMessageBox::information(this, tr("User Data Folder"),
                             tr("Restart BeebEmMint to use %1.").arg(selected));
  }

  // Choose where quick saves and their backups are stored.
  QString QuickStateDirectory() const {
    const QDir current(QFile::decodeName(host.userPath.c_str()));
    return current.canonicalPath() == QDir(BundledUserData()).canonicalPath()
               ? StateDirectory()
               : current.filePath(QStringLiteral("BeebState"));
  }

  // Describe the device that already occupies the address window.
  QString JimDeviceConflict(bool ram) const {
    QString device;
    if (ram && Music5000Enabled)
      device = tr("Music 5000");
    else if (!ram && JimRam::Active != JimRam::Card::None)
      device = tr("JIM paged RAM card");
    else if (SASIHasImage())
      device = tr("Torch SASI");
    return device.isEmpty() ? QString() :
        tr("Disable %1 first. Both devices use the JIM address window.").arg(device);
  }

  // Leave the active card available to uncheck while disabling the other choices.
  void UpdateJimRamActions() {
    for (std::size_t i = 0; i < jimRamActions.size(); ++i) {
      auto *action = jimRamActions[i];
      const QSignalBlocker blocker(action);
      const bool selected = JimRam::Active == static_cast<JimRam::Card>(i + 1);
      action->setChecked(selected);
      action->setEnabled(selected || JimRam::Active == JimRam::Card::None);
    }
  }

  // Refuse overlapping JIM devices before changing the selected card.
  void SetJimCard(JimRam::Card card) {
    const auto conflict = card != JimRam::Card::None ? JimDeviceConflict(true) : QString();
    if (conflict.isEmpty()) {
      jimRamLaunchPreference.reset();
      JimRam::Select(card);
    }
    UpdateJimRamActions();
    if (!conflict.isEmpty())
      QMessageBox::warning(this, tr("JIM paged RAM card"), conflict);
  }

  // Keep the Music 5000 action in sync if its enable request is refused.
  void SetMusic5000(bool enabled) {
    const auto conflict = enabled ? JimDeviceConflict(false) : QString();
    if (!conflict.isEmpty()) {
      const QSignalBlocker blocker(music5000Action);
      music5000Action->setChecked(Music5000Enabled);
      QMessageBox::warning(this, music5000Action->text(), conflict);
      return;
    }
    Music5000Reset();
    Music5000Enabled = enabled;
    if (enabled)
      Music5000Init();
  }

  // Register preference actions and load the saved application settings.
  void SetupPreferences(QtMenus &menus, bool smoke) {
    preferencesEnabled = !smoke;
    QSettings settings("BeebEmMint", "BeebEmMint");
    speechRequested = preferencesEnabled &&
                      settings.value("sound/speechEnabled", false).toBool();
    RefreshSpeech(false);
    hostSpeechRate =
        preferencesEnabled
            ? std::clamp(settings.value("tts/rate", 175).toInt(), 80, 350)
            : 175;
    hostSpeechAutoAction->setChecked(
        !preferencesEnabled || settings.value("tts/automatic", true).toBool());
    hostSpeechPunctuationAction->setChecked(
        preferencesEnabled &&
        settings.value("tts/punctuation", false).toBool());
    hostSpeechAction->setChecked(preferencesEnabled &&
                                 settings.value("tts/enabled", false).toBool());
    const auto defaultDriveFolder =
        QDir(QFile::decodeName(host.userPath.c_str())).filePath("DiscIms");
    hardDriveFolder =
        preferencesEnabled
            ? settings.value("hardware/hardDriveFolder", defaultDriveFolder)
                  .toString()
            : defaultDriveFolder;
    if (preferencesEnabled &&
        settings.value("hardware/ideEnabled", false).toBool())
      hardDriveRequested = HardDrive::Ide;
    else if (preferencesEnabled &&
             settings.value("hardware/scsiEnabled", false).toBool())
      hardDriveRequested = HardDrive::Scsi;
    SyncHardDriveForModel();
    if (preferencesEnabled) {
      const int savedFdc = settings.value("hardware/modelBFdc", 0).toInt();
      if (savedFdc >= 0 && savedFdc <= static_cast<int>(ModelBFdc::Opus)) {
        ModelBFloppyController = static_cast<ModelBFdc>(savedFdc);
        ResetFloppyController();
      }
    }
    auto option = [&](const char *id, const char *key, bool fallback,
                      auto apply) {
      const bool value = preferencesEnabled
                             ? settings.value(key, fallback).toBool()
                             : fallback;
      apply(value);
      savedOptions.emplace_back(QString::fromLatin1(key),
                                Toggle(menus, id, value, apply));
    };
    option("IDM_HARD_RESET_ON_ROM_CHANGE", "hardware/hardResetOnRomChange",
           true, [this](bool on) { hardResetOnRomChange = on; });
    TeletextSource =
        preferencesEnabled &&
                settings.value("teletext/packetServer", false).toBool()
            ? TeletextSourceType::IP
            : TeletextSourceType::File;
    const QDir teletextFolder(QFile::decodeName(host.userPath.c_str()) +
                              "/DiscIms");
    for (int channel = 0; channel < TELETEXT_CHANNEL_COUNT; ++channel) {
      const auto key = QStringLiteral("teletext/channel%1").arg(channel);
      const auto defaultFile =
          teletextFolder.filePath(QStringLiteral("txt%1.dat").arg(channel));
      const auto fallback =
          QFileInfo::exists(defaultFile) ? defaultFile : QString{};
      const int port =
          preferencesEnabled ? settings.value(key + "/port", 0).toInt() : 0;
      TeletextPort[channel] =
          port > 0 && port <= 65535 ? port : TELETEXT_BASE_PORT + channel;
      TeletextIP[channel] = preferencesEnabled
                                ? settings.value(key + "/ip", "127.0.0.1")
                                      .toString()
                                      .toStdString()
                                : "127.0.0.1";
      const auto file = preferencesEnabled
                            ? settings.value(key + "/file", fallback).toString()
                            : fallback;
      TeletextFileName[channel] = QFile::encodeName(file).toStdString();
    }
    option("IDM_TELETEXT", "teletext/enabled", false, [](bool enabled) {
      TeletextAdapterEnabled = enabled;
      TeletextInit();
    });
    // Restore these after their guarded actions are connected.
    music5000Action = Toggle(menus, "IDM_MUSIC5000", Music5000Enabled,
                             [this](bool enabled) { SetMusic5000(enabled); });
    savedOptions.emplace_back(QStringLiteral("sound/music5000"), music5000Action);
    constexpr const char *jimIds[] = {"IDM_JIM_RAM64K", "IDM_JIM_RAM16M", "IDM_JIM_RAM4G"};
    for (std::size_t i = 0; i < jimRamActions.size(); ++i) {
      const auto card = static_cast<JimRam::Card>(i + 1);
      jimRamActions[i] = Toggle(menus, jimIds[i], false, [this, card](bool enabled) {
        SetJimCard(enabled ? card : JimRam::Card::None);
      });
    }
    UpdateJimRamActions();
    option("IDM_FREEZEINACTIVE", "window/freezeInactive", false,
           [this](bool on) { freezeInactive = on; });
    option("IDM_HIDECURSOR", "window/hideCursor", false, [this](bool on) {
      screen->setCursor(on ? Qt::BlankCursor : Qt::ArrowCursor);
    });
    option("IDM_DXSMOOTHING", "video/displaySmoothing", true,
           [this](bool on) { screen->SetSmoothing(on); });
    menus.Action("IDM_DXSMOOTHING")->setText(tr("Display Smoothing"));
    option("IDM_DXSMOOTHMODE7ONLY", "video/smoothTeletextOnly", false,
           [this](bool on) { screen->SetSmoothTeletextOnly(on); });
    option("IDM_TELETEXTHALFMODE", "video/teletextHalf", TeletextHalfMode,
           [](bool on) { TeletextHalfMode = on; });
    option("IDM_BASIC_HARDWARE_ONLY", "machine/basicHardwareOnly",
           BasicHardwareOnly, [](bool on) { BasicHardwareOnly = on; });
    option("IDM_WRITE_PROTECT_ON_LOAD", "disc/protectOnLoad", true,
           [this](bool on) { protectOnLoad = on; });
    option("IDM_SFX_DISCDRIVES", "sound/discDrives", true,
           [](bool on) { DiscDriveSoundEnabled = on; });

    // Register actions that already have their runtime callbacks connected.
    const std::pair<const char *, const char *> toggles[] = {
        {"sound/output", "IDM_SOUNDONOFF"},
        {"sound/chip", "IDM_SOUNDCHIP"},
        {"sound/relay", "IDM_SFX_RELAY"},
        {"sound/cassette", "IDM_TAPESOUND"},
        {"sound/partialSamples", "IDM_PART_SAMPLES"},
        {"sound/exponentialVolume", "IDM_EXPVOLUME"},
        {"tape/unlock", "IDM_UNLOCKTAPE"},
        {"video/fullscreenAspect", "IDM_MAINTAINASPECTRATIO"},
        {"video/showSpeedAndFps", "IDM_SHOW_SPEED_AND_FPS"},
        {"video/showKeyboardLeds", "IDM_SHOW_KBLEDS"},
        {"video/showDiscLeds", "IDM_SHOW_DISCLEDS"},
        {"printer/translateCrLf", "IDM_TRANSLATE_CRLF"},
    };
    for (const auto &[key, id] : toggles)
      savedOptions.emplace_back(QString::fromLatin1(key), menus.Action(id));

    const std::pair<const char *, const char *> choices[] = {
        {"sound/sampleRate", "IDM_44100KHZ"},
        {"sound/volume", "IDM_FULLVOLUME"},
        {"tape/speed", "IDM_TAPE_NORMAL"},
        {"video/monitor", "IDM_MONITOR_RGB"},
        {"video/discLedColour", "IDM_RED_LEDS"},
        {"video/motionBlur", "IDM_BLUR_OFF"},
        {"emulation/speed", "IDM_REALTIME"},
        {"capture/resolution", "IDM_CAPTURERES_DISPLAY"},
    };
    for (const auto &[key, id] : choices) {
      // An image writer may be missing, so leave its menu action disabled.
      const auto *action = findChild<QAction *>(QString::fromLatin1(id));
      if (action && action->actionGroup())
        savedChoices.emplace_back(QString::fromLatin1(key),
                                  action->actionGroup());
    }
    if (preferencesEnabled) {
      const auto cmos = settings.value("hardware/master128Cmos").toByteArray();
      if (cmos.size() == masterCmosSize)
        RTCSetCMOSData(
            Model::Master128,
            reinterpret_cast<const unsigned char *>(cmos.constData()),
            masterCmosSize);
      serialPath = settings.value("serial/device").toString();
      serialHardwareFlow =
          settings.value("serial/hardwareFlow", false).toBool();
      SerialSetHardwareFlowControl(serialHardwareFlow);
      RestoreMenuPreferences(settings);
      const auto jim = settings.value("hardware/jimRamCard",
          settings.value("hardware/jimRam64k", false).toBool() ? 1 : 0).toInt();
      if (jim >= 1 && jim <= 3)
        SetJimCard(static_cast<JimRam::Card>(jim));
    }

    if (preferencesEnabled) {
      KeyboardLinks =
          settings.value("hardware/keyboardLinks", KeyboardLinks).toUInt() &
          0xff;
      keyboard.Release();
      for (unsigned bit = 0; bit < breakoutBindings.size(); ++bit) {
        const auto key = QStringLiteral("breakout/pb%1").arg(bit);
        breakoutBindings[bit] = QKeySequence::fromString(
            settings.value(key).toString(), QKeySequence::PortableText);
      }
      for (int port = 0; port < 2; ++port) {
        const auto key = QStringLiteral("joystick/port%1").arg(port + 1);
        const auto source =
            settings.value(key + "/source", NoJoystick).toLongLong();
        if (source != AnalogueMouse && source != DigitalMouse)
          continue;
        joystickSources[port] = source;
        const auto fire =
            settings.value(key + "/fire", int(Qt::LeftButton)).toInt();
        joystickFireButtons[port] =
            (fire == Qt::MiddleButton || fire == Qt::RightButton)
                ? fire
                : int(Qt::LeftButton);
      }
      screen->SetMouseJoystickEnabled(joystickSources[0] < NoJoystick ||
                                      joystickSources[1] < NoJoystick);
    }

    autosavePreferences =
        Toggle(menus, "IDM_AUTOSAVE_PREFS_ALL",
               preferencesEnabled &&
                   settings.value("preferences/autosave", false).toBool(),
               [](bool) {});
    autosaveCmos =
        Toggle(menus, "IDM_AUTOSAVE_PREFS_CMOS",
               preferencesEnabled &&
                   settings.value("preferences/autosaveCmos", false).toBool(),
               [](bool) {});
    rememberFolders = Toggle(
        menus, "IDM_AUTOSAVE_PREFS_FOLDERS",
        preferencesEnabled &&
            settings.value("preferences/rememberFolders", false).toBool(),
        [](bool) {});
    if (rememberFolders->isChecked()) {
      discFolder = settings.value("folders/disc").toString();
      stateFolder = settings.value("folders/state").toString();
      tape.SetLastFolder(settings.value("folders/tape").toString());
    }
    Bind(menus, "IDM_SELECT_USER_DATA_FOLDER",
         [this] { ChooseUserDataFolder(); });
    Bind(menus, "IDM_MINT_IMPORT_ROM", [this] { ImportMediaImage(ImportMedia::Rom); });
    Bind(menus, "IDM_MINT_IMPORT_DISC", [this] { ImportMediaImage(ImportMedia::Disc); });
    Bind(menus, "IDM_MINT_IMPORT_TAPE", [this] { ImportMediaImage(ImportMedia::Tape); });
    Bind(menus, "IDM_MINT_SHOW_MEDIA_FOLDERS", [this] { ShowMediaFolders(); });
    Bind(menus, "IDM_MINT_IMPORT_BEEBEM", [this] {
      if (ImportBeebEmData(this, QDir(QFile::decodeName(host.userPath.c_str()))))
        statusBar()->showMessage(tr("Restart BeebEmMint to pick up newly imported ROMs and keyboard files."), 8000);
    });
    Bind(menus, "IDM_SAVE_PREFS", [this] {
      if (preferencesEnabled)
        SavePreferences(true);
    });
  }

  // Trigger enabled actions so saved preferences update the underlying devices.
  void RestoreMenuPreferences(const QSettings &settings) {
    dragCopyConfirmAction->setChecked(
        settings.value("edit/dragCopyConfirm", true).toBool());
    dragCopyAction->setChecked(settings.value("edit/dragCopy", false).toBool());
    rightClickConfirmAction->setChecked(
        settings.value("edit/rightClickPasteConfirm", true).toBool());
    rightClickPasteAction->setChecked(
        settings.value("edit/rightClickPaste", false).toBool());
    for (const auto &[key, action] : savedOptions) {
      if (action->isEnabled() &&
          settings.value(key, action->isChecked()).toBool() !=
              action->isChecked())
        action->trigger();
    }
    for (const auto &[key, group] : savedChoices) {
      const auto selection = settings.value(key).toString();
      for (auto *action : group->actions()) {
        if (action->objectName() == selection && action->isEnabled() &&
            !action->isChecked()) {
          action->trigger();
          break;
        }
      }
    }
  }

  // Store option states and selected command IDs in Qt settings.
  void WriteMenuPreferences(QSettings &settings) const {
    settings.setValue("edit/dragCopy", dragCopyAction->isChecked());
    settings.setValue("edit/dragCopyConfirm",
                      dragCopyConfirmAction->isChecked());
    settings.setValue("edit/rightClickPaste",
                      rightClickPasteAction->isChecked());
    settings.setValue("edit/rightClickPasteConfirm",
                      rightClickConfirmAction->isChecked());
    for (const auto &[key, action] : savedOptions)
      settings.setValue(key, action->isChecked());
    settings.setValue("hardware/jimRamCard",
                      static_cast<int>(jimRamLaunchPreference.value_or(JimRam::Active)));
    for (const auto &[key, group] : savedChoices) {
      if (const auto *selected = group->checkedAction())
        settings.setValue(key, selected->objectName());
    }
  }

  // Store the current keyboard mode and mapping options.
  void SavePreferences(bool manual) {
    QSettings settings("BeebEmMint", "BeebEmMint");
    settings.setValue("preferences/autosave", autosavePreferences->isChecked());
    settings.setValue("preferences/autosaveCmos", autosaveCmos->isChecked());
    if (manual || autosaveCmos->isChecked() ||
        autosavePreferences->isChecked()) {
      const auto *cmos =
          reinterpret_cast<const char *>(RTCGetCMOSData(Model::Master128));
      settings.setValue("hardware/master128Cmos",
                        QByteArray(cmos, masterCmosSize));
    }
    settings.setValue("preferences/rememberFolders",
                      rememberFolders->isChecked());
    if (manual || autosavePreferences->isChecked()) {
      WriteMenuPreferences(settings);
      settings.setValue("serial/device", serialPath);
      settings.setValue("serial/hardwareFlow", serialHardwareFlow);
      keyboard.SavePreferences(settings);
      settings.setValue("hardware/keyboardLinks", KeyboardLinks);
      settings.setValue("sound/speechEnabled", speechRequested);
      settings.setValue("tts/enabled", hostSpeechAction->isChecked());
      settings.setValue("tts/automatic", hostSpeechAutoAction->isChecked());
      settings.setValue("tts/punctuation",
                        hostSpeechPunctuationAction->isChecked());
      settings.setValue("tts/rate", hostSpeechRate);
      settings.setValue("hardware/modelBFdc",
                        static_cast<int>(ModelBFloppyController));
      settings.setValue("teletext/packetServer",
                        TeletextSource == TeletextSourceType::IP);
      for (int channel = 0; channel < TELETEXT_CHANNEL_COUNT; ++channel) {
        const auto key = QStringLiteral("teletext/channel%1").arg(channel);
        settings.setValue(key + "/file",
                          QFile::decodeName(TeletextFileName[channel].c_str()));
        settings.setValue(key + "/ip",
                          QString::fromStdString(TeletextIP[channel]));
        settings.setValue(key + "/port", TeletextPort[channel]);
      }
      settings.setValue("hardware/hardDriveFolder", hardDriveFolder);
      settings.setValue("hardware/scsiEnabled",
                        hardDriveRequested == HardDrive::Scsi);
      settings.setValue("hardware/ideEnabled",
                        hardDriveRequested == HardDrive::Ide);
      settings.setValue("amx/enabled", amxPreference);
      settings.setValue("amx/leftRightMiddle", AMXLRForMiddle);
      settings.setValue("amx/width", amxMapWidth);
      settings.setValue("amx/adjustment", amxPercent);
      for (unsigned bit = 0; bit < breakoutBindings.size(); ++bit)
        settings.setValue(
            QStringLiteral("breakout/pb%1").arg(bit),
            breakoutBindings[bit].toString(QKeySequence::PortableText));
      for (int port = 0; port < 2; ++port) {
        const auto key = QStringLiteral("joystick/port%1").arg(port + 1);
        const auto source = joystickSources[port];
        settings.setValue(key + "/source",
                          source < NoJoystick ? source : NoJoystick);
        if (source < NoJoystick)
          settings.setValue(key + "/fire", joystickFireButtons[port]);
        else
          settings.remove(key + "/fire");
      }
    }
    if (rememberFolders->isChecked()) {
      settings.setValue("folders/disc", discFolder);
      settings.setValue("folders/state", stateFolder);
      settings.setValue("folders/tape", tape.LastFolder());
    } else {
      settings.remove("folders/disc");
      settings.remove("folders/state");
      settings.remove("folders/tape");
    }
    settings.sync();
    if (settings.status() != QSettings::NoError) {
      QMessageBox::warning(
          this, tr("Preferences"),
          tr("Could not save preferences to %1.").arg(settings.fileName()));
    } else if (manual) {
      statusBar()->showMessage(
          tr("Preferences saved to %1").arg(settings.fileName()), 8000);
    }
  }

  // Measure guest CPU cycles and presented frames over the same wall-clock interval.
  void UpdateTitleRate() {
    if (rateClock.elapsed() < 1000)
      return;
    const double seconds = rateClock.restart() / 1000.0;
    UpdateMediaStatus();
    if (showRate) {
      titleRate = tr("  Speed: %1  fps: %2")
                      .arg(measuredCycles / (2'000'000.0 * seconds), 0, 'f', 2)
                      .arg(qRound(presentedFrames / seconds));
      UpdateWindowTitle();
    }
    measuredCycles = 0;
    presentedFrames = 0;
  }

  // Compose the title from the model, speed counters, and optional Econet station.
  void UpdateWindowTitle() {
    const auto model = QString::fromLatin1(GetModelName(MachineType));
    QString title = QStringLiteral("BeebEmMint - %1").arg(model) + titleRate;
    if (showEconetStation && EconetEnabled)
      title += tr("  Econet %1.%2")
                   .arg(int(EconetNetworkID))
                   .arg(int(EconetStationID));
    setWindowTitle(title);
  }

  // Create the mutually exclusive model choices and bind model switching.
  void SetupModelMenus(QtMenus &menus) {
    auto *modelsMenu = new QActionGroup(this);
    const char *ids[] = {"IDM_MODELB", "IDM_MODELBINT", "IDM_MODELBPLUS",
                         "IDM_MASTER128", "IDM_MASTER_ET"};
    for (int index = 0; index < MODEL_COUNT; ++index) {
      const auto model = static_cast<Model>(index);
      auto *action = menus.Action(ids[index]);
      modelsMenu->addAction(action);
      action->setCheckable(true);
      action->setChecked(model == MachineType);
      modelActions[index] = action;
      connect(action, &QAction::triggered, this,
              [this, model] { SwitchModel(model); });
    }
  }

  // Check the required ROMs and change the running BBC model.
  void SwitchModel(Model model) {
    const auto previous = MachineType;
    if (model == previous)
      return;
    auto restoreSelection = [&] {
      modelActions[static_cast<int>(previous)]->setChecked(true);
    };

    const QDir romFolder(QFile::decodeName(host.userPath.c_str()) +
                         "/BeebFile");
    const int invalid = FirstInvalidModelRom(RomConfig, model, romFolder);
    if (invalid >= 0) {
      restoreSelection();
      QMessageBox::warning(
          this, tr("BBC Model"),
          tr("A required %1 ROM is missing or unreadable:\n%2\n\n"
             "Choose the model in Hardware → Edit ROM Configuration to set its "
             "ROM files.")
              .arg(QString::fromLatin1(GetModelName(model)),
                   QFile::decodeName(
                       RomConfig.GetFileName(model, invalid).c_str())));
      return;
    }

    const bool changingController = UsesWd1770(previous) != UsesWd1770(model) ||
                                    previous == Model::MasterET ||
                                    model == Model::MasterET ||
                                    previous == Model::B || model == Model::B;
    if (changingController && !CanChangeFloppyMedia()) {
      restoreSelection();
      QMessageBox::warning(
          this, tr("BBC Model"),
          tr("Wait for disc activity to finish before switching models."));
      return;
    }
    const bool detachMaster512 =
        TubeType == TubeDevice::Master512CoPro && model != Model::Master128;
    auto prompt = tr("Switch to %1 and reset the BBC? This clears RAM.")
                      .arg(QString::fromLatin1(GetModelName(model)));
    if (detachMaster512)
      prompt += tr("\nThe Master 512 will be disconnected on this model.");
    if (changingController && (DiscInfo[0].Loaded || DiscInfo[1].Loaded))
      prompt += tr("\nThe mounted discs will be ejected because the floppy "
                   "controller changes.");
    if (QMessageBox::question(this, tr("BBC Model"), prompt) !=
            QMessageBox::Yes ||
        !tape.ConfirmReplace()) {
      restoreSelection();
      return;
    }

    if (debuggerDialog)
      debuggerDialog->close();
    pauseAction->setChecked(false);
    if (changingController && (!EjectDisc(0) || !EjectDisc(1))) {
      restoreSelection();
      return;
    }
    SerialEjectTape();
    MachineType = model;
    if (detachMaster512)
      TubeType = TubeDevice::None;
    ResetMachine(false, true);
    UpdateModelControls();
    UpdateTubeMenu();
    screen->setFocus();
  }

  // Refresh hardware options that depend on the current BBC model.
  void UpdateModelControls() {
    modelActions[static_cast<int>(MachineType)]->setChecked(true);
    UpdateFdcMenu();
    UpdateDrive(0);
    UpdateDrive(1);
    UpdateWindowTitle();
  }

  // Refresh second-processor actions for the current model and selection.
  void UpdateTubeMenu() {
    tubeNone->setChecked(TubeType == TubeDevice::None);
    tube65C02->setChecked(TubeType == TubeDevice::Acorn65C02);
    tubeAcornZ80->setChecked(TubeType == TubeDevice::AcornZ80);
    tubeTorchZ80->setChecked(TubeType == TubeDevice::TorchZ80);
    if (debuggerParasite) {
      const bool available = TubeType == TubeDevice::Acorn65C02 ||
                             DebugUsesZ80() || DebugUsesArm();
      debuggerParasite->setEnabled(available);
      if (!available)
        debuggerParasite->setChecked(false);
    }
    tubeMaster512->setChecked(TubeType == TubeDevice::Master512CoPro);
    tubeAcornArm->setChecked(TubeType == TubeDevice::AcornArm);
    tubeSprowArm->setChecked(TubeType == TubeDevice::SprowArm);
    tubeMaster512->setEnabled(MachineType == Model::Master128);
  }

  // Bind second-processor choices to ROM checks and machine resets.
  void SetupTubeMenu(QtMenus &menus) {
    auto *group = new QActionGroup(this);
    tubeNone = menus.Action("IDM_TUBE_NONE");
    tube65C02 = menus.Action("IDM_TUBE_ACORN65C02");
    tubeAcornZ80 = menus.Action("IDM_TUBE_ACORNZ80");
    tubeTorchZ80 = menus.Action("IDM_TUBE_TORCHZ80");
    tubeMaster512 = menus.Action("IDM_TUBE_MASTER512");
    tubeAcornArm = menus.Action("IDM_TUBE_ACORNARM");
    tubeSprowArm = menus.Action("IDM_TUBE_SPROWARM");
    const std::pair<QAction *, TubeDevice> choices[] = {
        {tubeNone, TubeDevice::None},
        {tube65C02, TubeDevice::Acorn65C02},
        {tubeAcornZ80, TubeDevice::AcornZ80},
        {tubeTorchZ80, TubeDevice::TorchZ80},
        {tubeMaster512, TubeDevice::Master512CoPro},
        {tubeAcornArm, TubeDevice::AcornArm},
        {tubeSprowArm, TubeDevice::SprowArm},
    };
    for (const auto &[action, selected] : choices) {
      group->addAction(action);
      action->setCheckable(true);
      connect(action, &QAction::triggered, this, [this, selected] {
        if (selected == TubeType)
          return;
        UpdateTubeMenu();
        const auto romError = LoadTubeRom(selected, host.GetUserDataPath());
        if (!romError.isEmpty()) {
          QMessageBox::warning(this, tr("Second Processor"), romError);
          return;
        }
        if (QMessageBox::question(this, tr("Second Processor"),
                                  tr("Change the second processor and reset "
                                     "the BBC? This clears RAM.")) !=
                QMessageBox::Yes ||
            !tape.ConfirmReplace())
          return;
        TubeType = selected;
        ResetMachine();
        UpdateTubeMenu();
      });
    }
    UpdateTubeMenu();
  }

  // Reinitialise Econet with the current configuration and station selection.
  void ResetEconet() {
    EconetEnabled = econetRequested || MachineType == Model::MasterET;
    const QDir active(QFile::decodeName(host.GetUserDataPath()));
    const QDir bundled(BundledUserData());
    auto setPath = [&](auto &destination, const QString &name) {
      const auto path = active.filePath(name);
      const auto local = QFile::encodeName(
          QFileInfo::exists(path) ? path : bundled.filePath(name));
      if (local.size() >= static_cast<qsizetype>(sizeof(destination)))
        return false;
      std::memcpy(destination, local.constData(), local.size() + 1);
      return true;
    };
    const QByteArray oldConfig(EconetCfgPath);
    const bool useEconet = EconetEnabled;
    if (useEconet && (!setPath(EconetCfgPath, QStringLiteral("Econet.cfg")) ||
                      !setPath(AUNMapPath, QStringLiteral("AUNMap"))))
      EconetEnabled = false;
    if (econetStationOverride)
      EconetStationID = static_cast<unsigned char>(econetStationOverride);
    else if (oldConfig != EconetCfgPath)
      EconetStationID = 0;
    EconetReset();
    {
      const QSignalBlocker blocker(econetAction);
      econetAction->setChecked(EconetEnabled);
      econetAction->setEnabled(MachineType != Model::MasterET ||
                               !EconetEnabled);
    }
    if (useEconet && !EconetEnabled) {
      EconetStationID = 0;
      statusBar()->showMessage(tr("Econet could not start. Check Econet.cfg "
                                  "and the station’s UDP port."),
                               8000);
    }
    UpdateWindowTitle();
  }

  enum class HardDrive { None, Scsi, Ide };

  // Identify the active host hard-drive controller.
  static HardDrive ActiveHardDrive() {
    if (SCSIDriveEnabled)
      return HardDrive::Scsi;
    if (IDEDriveEnabled)
      return HardDrive::Ide;
    return HardDrive::None;
  }

  // Attach a folder of images to the selected hard-drive controller.
  bool MountHardDrive(HardDrive type, const QString &folder) {
    const auto path = QFile::encodeName(folder);
    const auto error = type == HardDrive::Scsi ? SCSISetFolder(path.constData())
                                               : IDESetFolder(path.constData());
    if (!error.empty()) {
      QMessageBox::warning(this, tr("Hard Drive"),
                           QFile::decodeName(error.c_str()));
      return false;
    }
    if (type == HardDrive::Scsi)
      IDESetFolder(nullptr);
    else
      SCSISetFolder(nullptr);
    return true;
  }

  // Refresh hard-drive actions for the current controller and model.
  void UpdateHardDriveMenu() {
    const QSignalBlocker scsiBlocker(scsiAction);
    const QSignalBlocker ideBlocker(ideAction);
    const bool supported = MachineType != Model::MasterET;
    scsiAction->setEnabled(supported);
    ideAction->setEnabled(supported);
    scsiAction->setChecked(SCSIDriveEnabled);
    ideAction->setChecked(IDEDriveEnabled);
  }

  // Reconcile the requested hard-drive controller with the current BBC model.
  void SyncHardDriveForModel() {
    if (MachineType == Model::MasterET) {
      if (SCSIDriveEnabled)
        SCSISetFolder(nullptr);
      if (IDEDriveEnabled)
        IDESetFolder(nullptr);
    } else if (hardDriveRequested != HardDrive::None &&
               ActiveHardDrive() == HardDrive::None &&
               !MountHardDrive(hardDriveRequested, hardDriveFolder)) {
      hardDriveRequested = HardDrive::None;
    }
    UpdateHardDriveMenu();
  }

  // Check that disk activity allows a safe media change.
  bool CanChangeHardDriveMedia() {
    if (!SCSIBusy() && !IDEBusy())
      return true;
    QMessageBox::warning(this, tr("Hard Drive"),
                         tr("Wait for hard drive activity to finish before "
                            "changing the mounted images."));
    return false;
  }

  // Enable or disable the selected hard-drive controller.
  void ToggleHardDrive(HardDrive type, bool on) {
    if (CanChangeHardDriveMedia()) {
      if (on) {
        if (MountHardDrive(type, hardDriveFolder))
          hardDriveRequested = type;
      } else if (ActiveHardDrive() == type) {
        if (type == HardDrive::Scsi)
          SCSISetFolder(nullptr);
        else
          IDESetFolder(nullptr);
        hardDriveRequested = HardDrive::None;
      }
    }
    UpdateHardDriveMenu();
  }

  // Choose a folder of hard-drive images and offer a controller change when needed.
  void ChooseHardDriveFolder() {
    const auto start = QDir(hardDriveFolder).exists()
                           ? hardDriveFolder
                           : QFile::decodeName(host.userPath.c_str());
    const auto folder = QFileDialog::getExistingDirectory(
        this, tr("Select Hard Drive Folder"), start,
        QFileDialog::DontUseNativeDialog);
    if (folder.isEmpty() || folder == hardDriveFolder)
      return;

    const auto active = ActiveHardDrive();
    if (active != HardDrive::None) {
      if (!CanChangeHardDriveMedia())
        return;
      const QDir selected(folder);
      const bool hasScsi =
          !selected.entryList({"scsi?.dat", "sasi0.dat"}, QDir::Files)
               .isEmpty();
      const bool hasIde =
          !selected.entryList({"ide?.dat"}, QDir::Files).isEmpty();
      auto controller = active;
      if (active == HardDrive::Scsi && !hasScsi && hasIde)
        controller = HardDrive::Ide;
      if (active == HardDrive::Ide && !hasIde && hasScsi)
        controller = HardDrive::Scsi;
      if (controller != active) {
        const auto prompt = controller == HardDrive::Ide
                                ? tr("This folder contains IDE images. Switch "
                                     "from SCSI to IDE?")
                                : tr("This folder contains SCSI or Torch SASI "
                                     "images. Switch from IDE to SCSI?");
        if (QMessageBox::question(this, tr("Hard Drive"), prompt) !=
            QMessageBox::Yes)
          return;
      }
      if (!MountHardDrive(controller, folder))
        return;
      hardDriveRequested = controller;
      UpdateHardDriveMenu();
    }
    hardDriveFolder = folder;
    statusBar()->showMessage(tr("Hard drive folder: %1").arg(folder), 5000);
  }

  // Extract into a staging directory in a worker process so the UI can stay responsive.
  void ImportHardDriveImages() {
    if (hardDriveImport) {
      statusBar()->showMessage(tr("A hard drive import is already running."),
                               5000);
      return;
    }
    const auto archive = QFileDialog::getOpenFileName(
        this, tr("Import Hard Drive Images"), hardDriveFolder,
        tr("ZIP archives (*.zip)"));
    if (archive.isEmpty() || !CanChangeHardDriveMedia())
      return;

    const auto warn = [this](const QString &message) {
      QMessageBox::warning(this, tr("Import Hard Drive Images"), message);
    };
    const auto dataHome =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    const auto root = QDir(dataHome).filePath("BeebEmMint/HardDrives");
    if (dataHome.isEmpty() || !QDir().mkpath(root)) {
      warn(tr("Could not create the hard drive import folder."));
      return;
    }
    auto output =
        std::make_shared<QTemporaryDir>(QDir(root).filePath("Images-XXXXXX"));
    if (!output->isValid()) {
      warn(tr("Could not create an import folder in %1.").arg(root));
      return;
    }

    auto *process = new QProcess(this);
    hardDriveImport = process;
    auto *timeout = new QTimer(process);
    timeout->setSingleShot(true);
    const auto finish = [this, process, timeout, output](const QString &error,
                                                         bool mediaUnchanged) {
      if (hardDriveImport != process)
        return;
      const auto importedImages = output;
      timeout->stop();
      hardDriveImport = nullptr;
      process->deleteLater();
      statusBar()->clearMessage();
      if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("Import Hard Drive Images"), error);
        return;
      }
      FinishHardDriveImport(*importedImages, mediaUnchanged);
    };
    connect(timeout, &QTimer::timeout, process, [process] {
      process->setProperty("importTimedOut", true);
      process->kill();
    });
    connect(process, &QProcess::errorOccurred, this,
            [process, finish](QProcess::ProcessError error) {
              if (error == QProcess::FailedToStart)
                finish(process->errorString(), false);
            });
    // Only auto-mount the result if the active hardware and folder still match the original request.
    const auto originalController = ActiveHardDrive();
    const auto originalFolder = hardDriveFolder;
    const auto originalModel = MachineType;
    connect(
        process, &QProcess::finished, this,
        [this, process, finish, originalController, originalFolder,
         originalModel](int exitCode, QProcess::ExitStatus status) {
          QString error;
          if (process->property("importTimedOut").toBool()) {
            error = tr("The hard drive import timed out.");
          } else if (status != QProcess::NormalExit || exitCode != 0) {
            error = QString::fromLocal8Bit(process->readAllStandardError())
                        .trimmed();
            if (error.isEmpty())
              error = tr(
                  "Could not import hard drive images from the ZIP archive.");
          }
          finish(error, originalController == ActiveHardDrive() &&
                            originalFolder == hardDriveFolder &&
                            originalModel == MachineType);
        });
    statusBar()->showMessage(tr("Importing hard drive images…"));
    timeout->start(60000);
    process->start(QCoreApplication::applicationFilePath(),
                   {ZipWorkerOption, "hard-drive", archive, output->path()});
  }

  // Keep successfully extracted images and mount them when the current hardware still
  // matches.
  void FinishHardDriveImport(QTemporaryDir &output, bool mediaUnchanged) {
    const QDir imported(output.path());
    const bool hasScsi =
        !imported.entryList({"scsi?.dat", "sasi0.dat"}, QDir::Files).isEmpty();
    const bool hasIde =
        !imported.entryList({"ide?.dat"}, QDir::Files).isEmpty();
    const auto active = ActiveHardDrive();
    const bool matchingController = (active == HardDrive::Scsi && hasScsi) ||
                                    (active == HardDrive::Ide && hasIde);
    const bool mounted = mediaUnchanged && matchingController && !SCSIBusy() &&
                         !IDEBusy() && MountHardDrive(active, output.path());
    if (mounted || (mediaUnchanged && active == HardDrive::None))
      hardDriveFolder = output.path();
    output.setAutoRemove(false);
    if (!mounted && (!mediaUnchanged || active != HardDrive::None)) {
      QMessageBox::information(
          this, tr("Import Hard Drive Images"),
          tr("Images imported to %1. Use Select Hard Drive Folder when you are "
             "ready to mount them.")
              .arg(output.path()));
    } else {
      statusBar()->showMessage(
          mounted ? tr("Imported and mounted hard drive images.")
                  : tr("Imported images. Turn on the matching hard drive "
                       "controller."),
          7000);
    }
  }

  // Refresh the selected floppy controller and its availability.
  void UpdateFdcMenu() {
    auto *native = findChild<QAction *>("IDM_8271");
    auto *board = findChild<QAction *>("IDM_FDC_DLL");
    const bool modelB = MachineType == Model::B;
    native->setEnabled(modelB);
    board->setEnabled(modelB);
    native->setChecked(NativeFDC);
    board->setChecked(modelB && !NativeFDC);
  }

  // Change the Model B floppy controller after confirming that media can be changed.
  void SelectModelBFdc(ModelBFdc controller) {
    if (MachineType != Model::B || controller == ModelBFloppyController) {
      UpdateFdcMenu();
      return;
    }
    if (!CanChangeFloppyMedia()) {
      UpdateFdcMenu();
      QMessageBox::warning(
          this, tr("Floppy Controller"),
          tr("Wait for disc activity to finish before switching boards."));
      return;
    }
    auto prompt =
        tr("Switch floppy controller and reset the BBC? This clears RAM.");
    if (DiscInfo[0].Loaded || DiscInfo[1].Loaded)
      prompt += tr("\nMounted discs will be ejected.");
    if (controller != ModelBFdc::Native8271)
      prompt += tr("\nLoad the matching filing-system ROM in Hardware → Edit "
                   "ROM Configuration.");
    if (QMessageBox::question(this, tr("Floppy Controller"), prompt) ==
            QMessageBox::Yes &&
        EjectDisc(0) && EjectDisc(1)) {
      ModelBFloppyController = controller;
      ResetMachine();
      UpdateDrive(0);
      UpdateDrive(1);
    }
    UpdateFdcMenu();
  }

  // Present the Model B floppy controller choices.
  void ChooseModelBFdc() {
    const QStringList boards{tr("Acorn 1770 DFS"), tr("Watford DDFS"),
                             tr("Opus DDOS")};
    const int current = static_cast<int>(ModelBFloppyController);
    bool accepted = false;
    const auto board = QInputDialog::getItem(
        this, tr("Select FDC Board"), tr("Floppy controller"), boards,
        current > 0 ? current - 1 : 0, false, &accepted);
    if (accepted)
      SelectModelBFdc(static_cast<ModelBFdc>(boards.indexOf(board) + 1));
    else
      UpdateFdcMenu();
  }

  // Configure the source of data for the teletext adapter.
  void ChooseTeletextSource() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Select Teletext Data Source"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *source = new QComboBox(&dialog);
    source->addItems({tr("Capture Files"), tr("TCP/IP")});
    auto *form = new QFormLayout;
    form->addRow(tr("Source"), source);
    layout->addLayout(form);
    auto *panels = new QStackedWidget(&dialog);
    layout->addWidget(panels);
    auto *filePanel = new QWidget(panels);
    auto *networkPanel = new QWidget(panels);
    auto *filesLayout = new QGridLayout(filePanel);
    auto *networkLayout = new QGridLayout(networkPanel);
    networkLayout->addWidget(new QLabel(tr("IP address"), networkPanel), 0, 1);
    networkLayout->addWidget(new QLabel(tr("Port"), networkPanel), 0, 2);
    panels->addWidget(filePanel);
    panels->addWidget(networkPanel);
    std::array<QLineEdit *, TELETEXT_CHANNEL_COUNT> files{}, hosts{};
    std::array<QSpinBox *, TELETEXT_CHANNEL_COUNT> ports{};
    for (int channel = 0; channel < TELETEXT_CHANNEL_COUNT; ++channel) {
      const auto label = tr("Channel %1").arg(channel + 1);
      files[channel] = new QLineEdit(
          QFile::decodeName(TeletextFileName[channel].c_str()), filePanel);
      auto *browse = new QPushButton(tr("Browse…"), filePanel);
      filesLayout->addWidget(new QLabel(label, filePanel), channel, 0);
      filesLayout->addWidget(files[channel], channel, 1);
      filesLayout->addWidget(browse, channel, 2);
      connect(browse, &QPushButton::clicked, &dialog,
              [this, &dialog, field = files[channel]] {
                const auto start =
                    field->text().isEmpty()
                        ? QFile::decodeName(host.userPath.c_str())
                        : field->text();
                const auto path = QFileDialog::getOpenFileName(
                    &dialog, tr("Open Teletext Capture"), start,
                    tr("Teletext capture files (*.dat);;All files (*)"));
                if (!path.isEmpty())
                  field->setText(path);
              });
      hosts[channel] = new QLineEdit(
          QString::fromStdString(TeletextIP[channel]), networkPanel);
      ports[channel] = new QSpinBox(networkPanel);
      ports[channel]->setRange(1, 65535);
      ports[channel]->setValue(TeletextPort[channel]);
      networkLayout->addWidget(new QLabel(label, networkPanel), channel + 1, 0);
      networkLayout->addWidget(hosts[channel], channel + 1, 1);
      networkLayout->addWidget(ports[channel], channel + 1, 2);
    }
    source->setCurrentIndex(TeletextSource == TeletextSourceType::IP ? 1 : 0);
    panels->setCurrentIndex(source->currentIndex());
    connect(source, &QComboBox::currentIndexChanged, panels,
            &QStackedWidget::setCurrentIndex);
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, [&] {
      const bool network = source->currentIndex() == 1;
      for (int channel = 0; channel < TELETEXT_CHANNEL_COUNT; ++channel) {
        if (network) {
          const auto address = hosts[channel]->text().trimmed().toLatin1();
          in_addr parsed{};
          if (inet_pton(AF_INET, address.constData(), &parsed) == 1)
            continue;
        } else {
          const auto path = files[channel]->text();
          if (path.isEmpty())
            continue;
          QFile file(path);
          if (QFileInfo(path).isFile() && file.open(QIODevice::ReadOnly) &&
              file.size() >= 1720)
            continue;
        }
        QMessageBox::warning(
            &dialog, dialog.windowTitle(),
            network ? tr("Enter a valid IPv4 address for channel %1.")
                          .arg(channel + 1)
                    : tr("Channel %1 needs a readable capture file with at "
                         "least two fields.")
                          .arg(channel + 1));
        return;
      }
      dialog.accept();
    });
    if (dialog.exec() != QDialog::Accepted)
      return;
    TeletextSource = source->currentIndex() == 1 ? TeletextSourceType::IP
                                                 : TeletextSourceType::File;
    for (int channel = 0; channel < TELETEXT_CHANNEL_COUNT; ++channel) {
      TeletextFileName[channel] =
          QFile::encodeName(files[channel]->text()).toStdString();
      TeletextIP[channel] = hosts[channel]->text().trimmed().toStdString();
      TeletextPort[channel] = ports[channel]->value();
    }
    TeletextInit();
  }

  // Connect hardware commands and initialise their availability.
  void SetupHardwareMenus(QtMenus &menus) {
    Bind(menus, "IDM_SELECT_TELETEXT_DATA_SOURCE",
         [this] { ChooseTeletextSource(); });
    Bind(menus, "IDM_8271", [this] { SelectModelBFdc(ModelBFdc::Native8271); });
    Bind(menus, "IDM_FDC_DLL", [this] { ChooseModelBFdc(); });
    menus.Action("IDM_8271")->setCheckable(true);
    menus.Action("IDM_FDC_DLL")->setCheckable(true);
    scsiAction = Toggle(menus, "IDM_SCSI_HARD_DRIVE", false, [this](bool on) {
      ToggleHardDrive(HardDrive::Scsi, on);
    });
    ideAction = Toggle(menus, "IDM_IDE_HARD_DRIVE", false, [this](bool on) {
      ToggleHardDrive(HardDrive::Ide, on);
    });
    Bind(menus, "IDM_SELECT_HARD_DRIVE_FOLDER",
         [this] { ChooseHardDriveFolder(); });
    Bind(menus, "IDM_IMPORT_HARD_DRIVE_IMAGES",
         [this] { ImportHardDriveImages(); });
    econetAction = Toggle(menus, "IDM_ECONET", false, [this](bool on) {
      if (MachineType != Model::MasterET)
        econetRequested = on;
      if (on)
        ResetMachine();
      else
        ResetEconet();
    });
    constexpr char romBankSuffixes[] = "0123456789ABCDEF";
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
      const QByteArray id =
          QByteArray("IDM_ALLOWWRITES_ROM") + romBankSuffixes[bank];
      writableRomActions[bank] =
          Toggle(menus, id.constData(), RomWritable[bank],
                 [bank](bool enabled) { RomWritable[bank] = enabled; });
    }
    Toggle(menus, "IDM_SOLIDISK_SWRAM_BOARD", SolidiskSWRAMBoardEnabled,
           [](bool enabled) { SolidiskSWRAMBoardEnabled = enabled; });
    Toggle(menus, "IDM_USER_PORT_RTC_MODULE", UserPortRTCEnabled,
           [](bool enabled) { UserPortRTCEnabled = enabled; });
    Bind(menus, "IDM_SET_KEYBOARD_LINKS", [this] { ChooseKeyboardLinks(); });
    Toggle(menus, "IDM_FLOPPY_DRIVE", Disc8271Enabled, [](bool enabled) {
      Disc8271Enabled = enabled;
      Disc1770Enabled = enabled;
    });
    Bind(menus, "IDM_BREAKOUT", [this] { ToggleBreakoutBox(); });
  }

  // Release an input pin driven by the user-port breakout panel.
  void ReleaseBreakoutPin(unsigned bit) {
    const unsigned mask = 1u << bit;
    if (breakoutHeldKeys[bit] && !(UserVIAState.ddrb & mask)) {
      if (breakoutWasHigh & mask)
        UserVIAState.irb |= mask;
      else
        UserVIAState.irb &= ~mask;
    }
    breakoutHeldKeys[bit] = 0;
  }

  // Release all breakout inputs when their host key state is lost.
  void ReleaseBreakoutKeys() {
    for (unsigned bit = 0; bit < breakoutHeldKeys.size(); ++bit)
      ReleaseBreakoutPin(bit);
  }

  // Translate a configured keyboard binding into a breakout-panel input.
  bool HandleBreakoutKey(QKeyEvent *event, bool down) {
    if (!breakoutDialog || !breakoutDialog->isVisible())
      return false;
    bool handled = false;
    for (unsigned bit = 0; bit < breakoutBindings.size(); ++bit) {
      const auto &binding = breakoutBindings[bit];
      const unsigned mask = 1u << bit;
      if (breakoutHeldKeys[bit] == event->key()) {
        handled = true;
        if (!down && !event->isAutoRepeat())
          ReleaseBreakoutPin(bit);
      } else if (down && !event->isAutoRepeat() && binding.count() == 1 &&
                 binding[0] == event->keyCombination() &&
                 !(UserVIAState.ddrb & mask)) {
        breakoutHeldKeys[bit] = event->key();
        breakoutWasHigh = (breakoutWasHigh & ~mask) | (UserVIAState.irb & mask);
        UserVIAState.irb &= ~mask;
        handled = true;
      }
    }
    return handled;
  }

  // Show or hide the user-port breakout panel.
  void ToggleBreakoutBox() {
    if (breakoutDialog) {
      ReleaseBreakoutKeys();
      breakoutDialog->setVisible(!breakoutDialog->isVisible());
      return;
    }

    breakoutDialog = std::make_unique<QDialog>(this);
    auto *dialog = breakoutDialog.get();
    dialog->setWindowTitle(tr("User Port Breakout Box"));
    auto *layout = new QGridLayout(dialog);
    layout->addWidget(new QLabel(tr("Pin"), dialog), 0, 0);
    layout->addWidget(new QLabel(tr("Pull input low"), dialog), 0, 1);
    layout->addWidget(new QLabel(tr("Output"), dialog), 0, 2);
    layout->addWidget(new QLabel(tr("Key"), dialog), 0, 3);
    screen->breakoutKey = [this](QKeyEvent *event, bool down) {
      return HandleBreakoutKey(event, down);
    };
    screen->releaseBreakoutKeys = [this] { ReleaseBreakoutKeys(); };
    connect(dialog, &QDialog::finished, this,
            [this] { ReleaseBreakoutKeys(); });

    std::array<QCheckBox *, 8> inputs{};
    std::array<QLabel *, 8> outputs{};
    for (int bit = 7; bit >= 0; --bit) {
      const int row = 8 - bit;
      layout->addWidget(new QLabel(QStringLiteral("PB%1").arg(bit), dialog),
                        row, 0);
      inputs[bit] = new QCheckBox(dialog);
      inputs[bit]->setAccessibleName(tr("Pull PB%1 low").arg(bit));
      outputs[bit] = new QLabel(dialog);
      layout->addWidget(inputs[bit], row, 1);
      layout->addWidget(outputs[bit], row, 2);
      auto *binding = new QKeySequenceEdit(breakoutBindings[bit], dialog);
      binding->setAccessibleName(tr("PB%1 key").arg(bit));
      layout->addWidget(binding, row, 3);
      auto *clearKey = new QPushButton(tr("Clear"), dialog);
      clearKey->setAccessibleName(tr("Clear PB%1 key").arg(bit));
      layout->addWidget(clearKey, row, 4);
      connect(clearKey, &QPushButton::clicked, dialog, [this, binding, bit] {
        binding->clear();
        breakoutBindings[bit] = QKeySequence();
      });
      connect(binding, &QKeySequenceEdit::editingFinished, dialog,
              [this, binding, bit] {
                const auto entered = binding->keySequence();
                const auto sequence =
                    entered.count() > 1 ? QKeySequence(entered[0]) : entered;
                binding->setKeySequence(sequence);
                breakoutBindings[bit] = sequence;
              });
      connect(inputs[bit], &QCheckBox::toggled, dialog, [bit](bool low) {
        const unsigned mask = 1u << bit;
        if (UserVIAState.ddrb & mask)
          return;
        if (low)
          UserVIAState.irb &= ~mask;
        else
          UserVIAState.irb |= mask;
      });
    }

    const auto refresh = [this, dialog, inputs, outputs] {
      if (!dialog->isVisible())
        return;
      for (unsigned bit = 0; bit < inputs.size(); ++bit) {
        const unsigned mask = 1u << bit;
        const bool output = UserVIAState.ddrb & mask;
        const QSignalBlocker block(inputs[bit]);
        inputs[bit]->setEnabled(!output);
        inputs[bit]->setChecked(!output && !(UserVIAState.irb & mask));
        outputs[bit]->setText(
            output ? ((UserVIAState.orb & mask) ? tr("High") : tr("Low"))
                   : tr("Input"));
      }
    };
    auto *timer = new QTimer(dialog);
    connect(timer, &QTimer::timeout, dialog, refresh);
    timer->start(50);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    auto *help = new QLabel(
        tr("Keys work when the BBC display has focus and this box is open."),
        dialog);
    help->setWordWrap(true);
    layout->addWidget(help, 9, 0, 1, 5);
    layout->addWidget(buttons, 10, 0, 1, 5);
    dialog->show();
    refresh();
  }

  // Update writable-ROM actions to match the assigned banks.
  void RefreshWritableRomActions() {
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
      const QSignalBlocker block(writableRomActions[bank]);
      writableRomActions[bank]->setChecked(RomWritable[bank]);
    }
  }

  // Edit the keyboard link switches used by the current BBC model.
  void ChooseKeyboardLinks() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Keyboard Links"));
    auto *layout = new QVBoxLayout(&dialog);
    const QString labels[] = {tr("Bit 0: Screen MODE on reset"),
                              tr("Bit 1: Screen MODE on reset"),
                              tr("Bit 2: Screen MODE on reset"),
                              tr("Bit 3: Reverse Shift-Break action"),
                              tr("Bit 4: Disc drive timing"),
                              tr("Bit 5: Disc drive timing"),
                              tr("Bit 6: Reserved"),
                              tr("Bit 7: Default filing system (NFS or DFS)")};
    std::array<QCheckBox *, 8> links{};
    for (int bit = 7; bit >= 0; --bit) {
      links[bit] = new QCheckBox(labels[bit], &dialog);
      links[bit]->setChecked(KeyboardLinks & (1u << bit));
      layout->addWidget(links[bit]);
    }
    auto *buttons = new QDialogButtonBox(
        QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    if (dialog.exec() != QDialog::Accepted)
      return;
    KeyboardLinks = 0;
    for (unsigned bit = 0; bit < links.size(); ++bit) {
      if (links[bit]->isChecked())
        KeyboardLinks |= 1u << bit;
    }
    keyboard.Release();
  }

  // Bind display, scaling, colour, and fullscreen options.
  void SetupDisplayMenus(QtMenus &menus) {
    auto *fullscreen = Toggle(menus, "IDM_FULLSCREEN", false, [this](bool on) {
      if (on)
        showFullScreen();
      else
        showNormal();
      screen->SetAspect(!on || fullscreenAspect);
    });
    fullscreen->setShortcut(QKeySequence(Qt::Key_F11));
    fullscreen->setAutoRepeat(false);
    addAction(fullscreen);
    Toggle(menus, "IDM_MAINTAINASPECTRATIO", true, [this](bool on) {
      fullscreenAspect = on;
      screen->SetAspect(!isFullScreen() || on);
    });
    Toggle(menus, "IDM_SHOW_SPEED_AND_FPS", showRate, [this](bool on) {
      showRate = on;
      titleRate.clear();
      measuredCycles = 0;
      presentedFrames = 0;
      rateClock.start();
      UpdateWindowTitle();
    });
    Toggle(menus, "IDM_SHOW_ECONET_STATION", false, [this](bool on) {
      showEconetStation = on;
      UpdateWindowTitle();
    });
    auto *hide = Toggle(menus, "IDM_HIDEMENU", false,
                        [this](bool on) { commandBar->setVisible(!on); });
    hide->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F10));
    addAction(hide);

    struct SizeItem {
      const char *id;
      int width;
      int height;
    };
    constexpr SizeItem sizes[] = {
        {"IDM_320X256", 320, 256},     {"IDM_640X512", 640, 512},
        {"IDM_800X600", 800, 600},     {"IDM_1024X512", 1024, 512},
        {"IDM_1024X768", 1024, 768},   {"IDM_1280X1024", 1280, 1024},
        {"IDM_1440X1080", 1440, 1080}, {"IDM_1600X1200", 1600, 1200},
    };
    for (const auto &item : sizes) {
      Bind(menus, item.id, [this, item, fullscreen] {
        if (fullscreen->isChecked())
          fullscreen->setChecked(false);
        else if (isFullScreen() || isMaximized())
          showNormal();
        screen->SetAspect(true);
        const int menuHeight =
            commandBar->isHidden() ? 0 : commandBar->sizeHint().height();
        const auto margins = contentsMargins();
        resize(item.width + margins.left() + margins.right(),
               item.height + titleBar->height() + menuHeight +
                   statusBar()->height() + margins.top() + margins.bottom());
      });
    }

    auto *monitors = new QActionGroup(this);
    constexpr std::pair<const char *, MonitorType> monitorItems[] = {
        {"IDM_MONITOR_RGB", MonitorType::RGB},
        {"IDM_MONITOR_BW", MonitorType::BW},
        {"IDM_MONITOR_AMBER", MonitorType::Amber},
        {"IDM_MONITOR_GREEN", MonitorType::Green},
    };
    for (const auto &[id, monitor] : monitorItems)
      Choice(menus, *monitors, id, monitor == MonitorType::RGB,
             [this, monitor] { host.SetMonitor(monitor); });

    auto *ledColors = new QActionGroup(this);
    Choice(menus, *ledColors, "IDM_RED_LEDS", true,
           [this] { host.greenDiscLEDs = false; });
    Choice(menus, *ledColors, "IDM_GREEN_LEDS", false,
           [this] { host.greenDiscLEDs = true; });
    Toggle(menus, "IDM_SHOW_KBLEDS", LEDs.ShowKB,
           [](bool on) { LEDs.ShowKB = on; });
    Toggle(menus, "IDM_SHOW_DISCLEDS", LEDs.ShowDisc,
           [](bool on) { LEDs.ShowDisc = on; });

    auto *blur = new QActionGroup(this);
    const std::pair<const char *, int> blurItems[] = {
        {"IDM_BLUR_OFF", 0},
        {"IDM_BLUR_2", 2},
        {"IDM_BLUR_4", 4},
        {"IDM_BLUR_8", 8},
    };
    for (const auto &[id, frames] : blurItems)
      Choice(menus, *blur, id, frames == 0,
             [this, frames] { host.SetMotionBlur(frames); });

    Bind(menus, "IDM_EDIT_PASTE", [this] { PasteClipboard(); });
    rightClickConfirmAction = menus.Action("IDM_RIGHT_CLICK_PASTE_CONFIRM");
    rightClickConfirmAction->setCheckable(true);
    rightClickConfirmAction->setChecked(true);
    rightClickConfirmAction->setEnabled(false);
    rightClickPasteAction =
        Toggle(menus, "IDM_RIGHT_CLICK_PASTE", false, [this](bool enabled) {
          rightClickConfirmAction->setEnabled(enabled);
        });
    screen->rightClickPaste = [this] {
      if (!rightClickPasteAction->isChecked())
        return false;
      PasteClipboard(rightClickConfirmAction->isChecked());
      return true;
    };
    dragCopyConfirmAction = menus.Action("IDM_DRAG_COPY_CONFIRM");
    dragCopyConfirmAction->setCheckable(true);
    dragCopyConfirmAction->setChecked(true);
    dragCopyConfirmAction->setEnabled(false);
    dragCopyAction =
        Toggle(menus, "IDM_DRAG_COPY", false, [this](bool enabled) {
          dragCopyConfirmAction->setEnabled(enabled);
          screen->SetDragCopyEnabled(enabled);
        });
    screen->copyTextSelection = [this](int first, int last, int columns) {
      const auto bytes = CopyTextCells(first, last, columns, [](int row) {
        char text[256]{};
        VideoGetText(text, row);
        return std::string(text);
      });
      const auto text = QString::fromLatin1(bytes.data(), bytes.size());
      if (text.trimmed().isEmpty())
        return;
      if (dragCopyConfirmAction->isChecked()) {
        QMessageBox question(QMessageBox::Question, tr("Copy"),
                             tr("Copy the selected BBC text to the clipboard?"),
                             QMessageBox::Cancel, this);
        auto *copy = question.addButton(tr("Copy"), QMessageBox::AcceptRole);
        question.setDefaultButton(QMessageBox::Cancel);
        question.exec();
        if (question.clickedButton() != copy)
          return;
      }
      QApplication::clipboard()->setText(text);
    };
    Bind(menus, "IDM_EDIT_COPY", [this] {
      if (!TeletextEnabled) {
        statusBar()->showMessage(tr("Screen text can be copied in MODE 7."),
                                 4000);
        return;
      }
      QApplication::clipboard()->setText(Mode7ScreenText());
    });
    Bind(menus, "IDM_TEXTVIEW", [this] {
      QDialog dialog(this);
      dialog.setWindowTitle(tr("Screen Reader Text View"));
      auto *layout = new QVBoxLayout(&dialog);
      auto *view = new QPlainTextEdit(
          TeletextEnabled ? Mode7ScreenText()
                          : tr("Text view is available in MODE 7."),
          &dialog);
      view->setReadOnly(true);
      layout->addWidget(view);
      auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
      connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::close);
      layout->addWidget(buttons);
      dialog.resize(580, 350);
      dialog.exec();
    });
  }

  // Clear the queued clipboard text or startup script.
  void CancelPaste() {
    pasteBytes.clear();
    pasteOffset = 0;
    bootScriptWaiting = false;
  }

  // Convert clipboard text and queue it for the BBC keyboard buffer.
  void PasteClipboard(bool confirm = false) {
    if (!ActiveKeyboardBuffer()) {
      statusBar()->showMessage(
          tr("Paste requires a supported BBC MOS keyboard buffer."), 4500);
      return;
    }
    const auto text = QApplication::clipboard()->text();
    if (text.isEmpty())
      return;
    constexpr qsizetype maxPasteCharacters = 64 * 1024;
    if (text.size() > maxPasteCharacters) {
      QMessageBox::warning(this, tr("Paste"),
                           tr("Paste up to 65,536 characters at a time."));
      return;
    }
    bool skipped = false;
    auto bytes = ClipboardTextForBbc(text, skipped);
    if (bytes.isEmpty()) {
      statusBar()->showMessage(
          tr("The clipboard contains no BBC keyboard text."), 4500);
      return;
    }
    if (confirm) {
      QMessageBox question(QMessageBox::Question, tr("Paste"),
                           tr("Paste clipboard text into the BBC?"),
                           QMessageBox::Cancel, this);
      auto *paste = question.addButton(tr("Paste"), QMessageBox::AcceptRole);
      question.setDefaultButton(QMessageBox::Cancel);
      // Tick pauses while a modal widget is active, without changing Pause.
      question.exec();
      if (question.clickedButton() != paste)
        return;
    }
    CancelPaste();
    pasteBytes = std::move(bytes);
    screen->setFocus();
    statusBar()->showMessage(
        skipped ? tr("Pasting BBC keyboard text. Unsupported characters were "
                     "skipped. Press Esc to stop.")
                : tr("Pasting BBC keyboard text. Press Esc to stop."),
        4500);
  }

  // Fill the guest buffer a little at a time as the MOS makes space.
  void FeedPaste() {
    if (pasteBytes.isEmpty())
      return;
    const auto *buffer = ActiveKeyboardBuffer();
    if (bootScriptWaiting) {
      constexpr unsigned waitFrames = 750;
      if (host.frames - bootScriptStartFrame >= waitFrames) {
        CancelPaste();
        const auto error =
            tr("Startup script timed out waiting for the BASIC prompt.");
        statusBar()->showMessage(error, 8000);
        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "%s", qPrintable(error));
        return;
      }
      if (!buffer || !HasBasicPrompt())
        return;
      bootScriptWaiting = false;
      statusBar()->showMessage(tr("Feeding startup commands to BBC BASIC."),
                               2500);
    }
    if (!buffer) {
      CancelPaste();
      return;
    }
    // Do not interleave with the MOS buffer reader/writer or their helpers.
    if (KeyboardBufferInUse(*buffer))
      return;
    while (pasteOffset < pasteBytes.size() &&
           InsertKeyboardByte(
               *buffer, static_cast<unsigned char>(pasteBytes[pasteOffset])))
      ++pasteOffset;
    if (pasteOffset == pasteBytes.size())
      CancelPaste();
  }

  // Read the text rows of the current Mode 7 screen.
  QString Mode7ScreenText() const {
    QStringList lines;
    for (int row = 0; row < CRTC_VerticalDisplayed; ++row) {
      char text[256]{};
      VideoGetText(text, row);
      auto line = QString::fromLatin1(text);
      while (line.endsWith(QLatin1Char(' ')))
        line.chop(1);
      lines.append(line);
    }
    while (!lines.isEmpty() && lines.last().isEmpty())
      lines.removeLast();
    return lines.join(QLatin1Char('\n'));
  }

  // Format a debugger value in hexadecimal with the requested width.
  static QString DebugHex(unsigned value, int digits) {
    return QStringLiteral("%1")
        .arg(value, digits, 16, QLatin1Char('0'))
        .toUpper();
  }

  // Read the current program counter of the selected second processor.
  static int64_t DebugParasitePC() {
    if (DebugUsesArm())
      return ArmTubeNextAddress();
    return DebugUsesZ80() ? pc : TubeProgramCounter;
  }

  // Test the selected second processor against its breakpoint conditions.
  bool ParasiteShouldStop() const {
    const auto address = DebugParasitePC();
    const auto &breakpoints = DebugUsesArm()   ? ArmBreakpoints()
                              : DebugUsesZ80() ? z80Breakpoints
                                               : parasiteBreakpoints;
    if (debuggerBreakpointsEnabled->isChecked()) {
      for (const auto &[range, name] : breakpoints) {
        if (range.first > address)
          break;
        if (address <= range.second)
          return true;
      }
    }
    unsigned char opcode;
    return TubeType == TubeDevice::Acorn65C02 &&
           debuggerBreakOnBrk->isChecked() &&
           DebugRead65C02Memory(address, opcode) && opcode == 0;
  }

  // Return the breakpoint list for the selected ARM variant.
  std::map<std::pair<uint32_t, uint32_t>, QString> &ArmBreakpoints() {
    return TubeType == TubeDevice::SprowArm ? sprowBreakpoints : armBreakpoints;
  }

  // Return the breakpoint list for the selected ARM variant.
  const std::map<std::pair<uint32_t, uint32_t>, QString> &
  ArmBreakpoints() const {
    return TubeType == TubeDevice::SprowArm ? sprowBreakpoints : armBreakpoints;
  }

  // Rebuild the displayed list from the active CPU's breakpoints.
  void RefreshBreakpointList() {
    debuggerBreakpointList->clear();
    const auto append = [this](const auto &breakpoints, const QString &prefix,
                               int digits = 4) {
      for (const auto &[point, name] : breakpoints) {
        auto label =
            prefix + QStringLiteral("&") + DebugHex(point.first, digits);
        if (point.first != point.second)
          label += QStringLiteral("-&") + DebugHex(point.second, digits);
        if (!name.isEmpty())
          label += QStringLiteral("  ") + name;
        debuggerBreakpointList->addItem(label);
      }
    };
    append(debuggerBreakpoints, tr("Host "));
    append(parasiteBreakpoints, tr("65C02 "));
    append(z80Breakpoints, tr("Z80 "));
    append(armBreakpoints, tr("Acorn ARM "), 8);
    append(sprowBreakpoints, tr("Sprow ARM "), 8);
  }

  // Check whether a host breakpoint, step target, or device event should pause execution.
  bool DebuggerShouldStop() const {
    if (parasiteBreakpointHit)
      return true;
    if (!debuggerHost->isChecked())
      return false;
    unsigned char opcode = 0xff;
    if (debuggerDeviceBreak || (ProgramCounter == stepOverAddress &&
                                GetCPURegisters().stack == stepOverStack))
      return true;
    if (debuggerBreakpointsEnabled->isChecked()) {
      for (const auto &[range, name] : debuggerBreakpoints) {
        if (range.first > ProgramCounter)
          break;
        if (ProgramCounter <= range.second)
          return true;
      }
    }
    return debuggerBreakOnBrk->isChecked() &&
           DebugReadHostMemory(ProgramCounter, opcode) && opcode == 0;
  }

  // Append the host CPU registers to the debugger console.
  void DebugPrintRegisters() {
    const auto cpu = GetCPURegisters();
    debuggerConsole->appendPlainText(
        QStringLiteral(
            "PC %1    A %2    X %3    Y %4    SP %5    P %6    Cycles %7")
            .arg(DebugHex(ProgramCounter, 4), DebugHex(cpu.a, 2),
                 DebugHex(cpu.x, 2), DebugHex(cpu.y, 2), DebugHex(cpu.stack, 2),
                 DebugHex(cpu.status, 2))
            .arg(static_cast<qlonglong>(TotalCycles)));
  }

  // Check whether the selected second processor is a Z80.
  static bool DebugUsesZ80() {
    return TubeType == TubeDevice::AcornZ80 || TubeType == TubeDevice::TorchZ80;
  }

  // Append the Z80 registers, including the alternate register set.
  void DebugPrintZ80Registers() {
    debuggerConsole->appendPlainText(
        tr("Z80 parasite: PC %1  SP %2  IX %3  IY %4  I %5  R %6")
            .arg(DebugHex(pc, 4), DebugHex(sp, 4), DebugHex(ix, 4),
                 DebugHex(iy, 4), DebugHex(ir >> 8, 2),
                 DebugHex(ir & 0xff, 2)));
    for (int alternate = 0; alternate < 2; ++alternate) {
      const auto &bank = regs[regs_sel ^ alternate];
      debuggerConsole->appendPlainText(
          (alternate ? tr("Alternate: ") : tr("Active: ")) +
          QStringLiteral("AF %1  BC %2  DE %3  HL %4")
              .arg(DebugHex(af[af_sel ^ alternate], 4), DebugHex(bank.bc, 4),
                   DebugHex(bank.de, 4), DebugHex(bank.hl, 4)));
    }
  }

  // Show the register state for the attached second processor.
  void DebugPrintParasiteRegisters() {
    const auto cpu = GetTube65C02Registers();
    debuggerConsole->appendPlainText(
        tr("65C02 parasite: PC %1  A %2  X %3  Y %4  SP %5  P %6")
            .arg(DebugHex(cpu.pc, 4), DebugHex(cpu.a, 2), DebugHex(cpu.x, 2),
                 DebugHex(cpu.y, 2), DebugHex(cpu.stack, 2),
                 DebugHex(cpu.status, 2)));
  }

  // Check whether the selected second processor is an ARM.
  static bool DebugUsesArm() {
    return TubeType == TubeDevice::AcornArm || TubeType == TubeDevice::SprowArm;
  }

  // Append the selected ARM's general and status registers.
  void DebugPrintArmRegisters() {
    ArmTubeRegisters cpu;
    if (!ReadArmTubeRegisters(cpu)) {
      debuggerConsole->appendPlainText(
          tr("The ARM second processor is unavailable."));
      return;
    }
    const bool sprow = TubeType == TubeDevice::SprowArm;
    QStringList lines{
        tr("%1: PC %2  %3 %4")
            .arg(sprow ? tr("Sprow ARM") : tr("Acorn ARM"),
                 DebugHex(cpu.address, 8),
                 sprow ? QStringLiteral("CPSR") : QStringLiteral("PSR"),
                 DebugHex(cpu.status, 8))};
    for (int index = 0; index < 16; index += 4) {
      QStringList row;
      for (int offset = 0; offset < 4; ++offset) {
        const int reg = index + offset;
        row.append(QStringLiteral("R%1 %2").arg(reg, 2).arg(
            DebugHex(cpu.values[reg], 8)));
      }
      lines.append(row.join(QStringLiteral("  ")));
    }
    debuggerConsole->appendPlainText(lines.join(QLatin1Char('\n')));
  }

  // Show registers for the debugger's current host or parasite attachment.
  void DebugPrintSelectedRegisters() {
    if (debuggerParasite->isChecked()) {
      if (DebugUsesArm()) {
        DebugPrintArmRegisters();
        return;
      }
      if (DebugUsesZ80()) {
        DebugPrintZ80Registers();
        return;
      }
      if (TubeType == TubeDevice::Acorn65C02) {
        DebugPrintParasiteRegisters();
        return;
      }
    }
    DebugPrintRegisters();
  }

  // Read watched addresses and refresh their displayed values.
  void RefreshDebuggerWatches() {
    int row = 0;
    for (const auto &[address, watch] : debuggerWatches) {
      const auto &[width, name] = watch;
      unsigned value = 0;
      bool readable = true;
      for (int byte = 0; byte < width; ++byte) {
        unsigned char part;
        if (!DebugReadHostMemory(address + byte, part)) {
          readable = false;
          break;
        }
        const int shift =
            debuggerBigEndian->isChecked() ? width - byte - 1 : byte;
        value |= unsigned(part) << (shift * 8);
      }
      const auto display =
          !readable ? QStringLiteral("--")
          : debuggerDecimal->isChecked()
              ? QString::number(value)
              : QStringLiteral("&") + DebugHex(value, width * 2);
      auto label = QStringLiteral("&%1  %2").arg(DebugHex(address, 4), display);
      if (!name.isEmpty())
        label += QStringLiteral("  ") + name;
      if (auto *item = debuggerWatchList->item(row))
        item->setText(label);
      else
        debuggerWatchList->addItem(label);
      ++row;
    }
    while (debuggerWatchList->count() > row)
      delete debuggerWatchList->takeItem(row);
  }

  // Read and display memory in the selected CPU's address space.
  void DebugPrintMemory(int first, int count, bool parasite = false) {
    const bool z80 = parasite && DebugUsesZ80();
    const auto read = z80 ? +[](int address, unsigned char& value) {
            value = PeekZ80Mem(address);
            return true;
        } : parasite ? DebugRead65C02Memory : DebugReadHostMemory;
    QStringList lines;
    if (parasite)
      lines.append(z80 ? tr("Z80 parasite memory")
                       : tr("65C02 parasite memory"));
    for (int row = first; row < first + count; row += 16) {
      QString line = DebugHex(row, 4) + QStringLiteral("  ");
      for (int byte = row; byte < std::min(row + 16, first + count); ++byte) {
        unsigned char value;
        line += read(byte, value) ? DebugHex(value, 2) + QLatin1Char(' ')
                                  : QStringLiteral("-- ");
      }
      lines.append(line);
    }
    debuggerConsole->appendPlainText(lines.join(QLatin1Char('\n')));
  }

  // Disassemble instructions for the selected CPU and address range.
  void DebugPrintCode(int address, int count, bool parasite = false) {
    if (parasite && DebugUsesZ80()) {
      QStringList lines{tr("Z80 parasite disassembly")};
      for (int index = 0; index < count; ++index) {
        char line[128]{};
        const int size = Z80Disassemble(address, line);
        lines.append(QString::fromLatin1(line));
        address = (address + size) & 0xffff;
      }
      debuggerConsole->appendPlainText(lines.join(QLatin1Char('\n')));
      return;
    }
    const auto read = parasite ? DebugRead65C02Memory : DebugReadHostMemory;
    const bool master =
        MachineType == Model::Master128 || MachineType == Model::MasterET;
    const auto cpu = parasite ? DebuggerCpu::CMOS65C02
                     : master ? DebuggerCpu::CMOS65SC12
                              : DebuggerCpu::NMOS6502;
    QStringList lines;
    if (parasite)
      lines.append(tr("65C02 parasite disassembly"));
    for (int index = 0; index < count; ++index) {
      unsigned char bytes[3]{};
      if (!read(address, bytes[0])) {
        lines.append(QStringLiteral("%1  --").arg(DebugHex(address, 4)));
        break;
      }
      const auto size = InstructionSize6502(bytes[0], cpu);
      QString encoded = DebugHex(bytes[0], 2);
      bool readable = true;
      for (int offset = 1; offset < size; ++offset) {
        if (!read((address + offset) & 0xffff, bytes[offset])) {
          readable = false;
          break;
        }
        encoded += QLatin1Char(' ') + DebugHex(bytes[offset], 2);
      }
      lines.append(
          QStringLiteral("%1  %2  %3")
              .arg(DebugHex(address, 4), encoded.leftJustified(8),
                   readable ? QString::fromStdString(Disassemble6502(
                                  address, bytes[0], bytes[1], bytes[2], cpu))
                            : tr("Operand in I/O space")));
      if (!readable)
        break;
      address = (address + size) & 0xffff;
    }
    debuggerConsole->appendPlainText(lines.join(QLatin1Char('\n')));
  }

  // Clear the previous stop condition before stepping through the selected memory regions.
  void DebugNext(int count) {
    pausedAtBreakpoint = false;
    skipBreakpointOnce = false;
    stepOverAddress = -1;
    debuggerDeviceBreak = false;
    const auto stop = [](void *context) {
      const auto &window = *static_cast<Window *>(context);
      return window.host.failed || window.DebuggerShouldStop();
    };
    if (!host.failed) {
      const auto result = StepDebuggerHost(count, debuggerRom->isChecked(),
                                           debuggerOs->isChecked(), stop, this);
      if (result == DebuggerStepResult::Limit)
        debuggerConsole->appendPlainText(tr(
            "Step limit reached. Check ROM or OS to step through firmware."));
      pausedAtBreakpoint =
          result == DebuggerStepResult::Breakpoint && !host.failed;
    }
    debuggerDeviceBreak = false;
    DebugPrintRegisters();
  }

  // Arrange to pause after a subroutine call, or step a single instruction otherwise.
  void DebugStepOver() {
    if (!paused || host.failed) {
      debuggerConsole->appendPlainText(
          tr("Break execution before stepping over an instruction."));
      return;
    }
    unsigned char opcode;
    if (!DebugReadHostMemory(ProgramCounter, opcode)) {
      debuggerConsole->appendPlainText(
          tr("The program counter is in I/O space."));
      return;
    }
    stepOverAddress = -1;
    pausedAtBreakpoint = false;
    skipBreakpointOnce = false;
    debuggerDeviceBreak = false;
    if (opcode != 0x20) {
      DebugNext(1);
      return;
    }
    stepOverAddress = (ProgramCounter + 3) & 0xffff;
    stepOverStack = GetCPURegisters().stack;
    pauseAction->setChecked(false);
    skipBreakpointOnce = true;
  }

  // Write the debugger console contents to a host text file.
  void SaveDebuggerConsole(int count) {
    auto lines = debuggerConsole->toPlainText().split(QLatin1Char('\n'));
    if (count > 0 && count < lines.size())
      lines = lines.mid(lines.size() - count);
    QFileDialog chooser(debuggerDialog.get(), tr("Save Debugger Console"), {},
                        tr("Text files (*.txt);;All files (*)"));
    chooser.setAcceptMode(QFileDialog::AcceptSave);
    chooser.setDefaultSuffix("txt");
    if (chooser.exec() != QDialog::Accepted)
      return;
    const auto bytes =
        (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8();
    QSaveFile file(chooser.selectedFiles().front());
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit())
      QMessageBox::warning(debuggerDialog.get(), tr("Save Debugger Console"),
                           tr("Could not save the console."));
  }

  // Convert a debugger argument using the requested radix.
  static int DebugNumber(QString text, int base = 16) {
    if (text.startsWith('&') || text.startsWith('$'))
      text.remove(0, 1);
    bool ok = false;
    const int value = text.toInt(&ok, base);
    return ok ? value : -1;
  }

  // Append the selected emulated device's registers and status.
  void DebugPrintDeviceState(const QString &device) {
    QString text;
    const auto byte = [](unsigned value) { return DebugHex(value, 2); };
    if (device == "v") {
      text =
          tr("Video: %1   CRTC %2 × %3   Start &%4   Cursor &%5")
              .arg(TeletextEnabled ? tr("Teletext") : tr("Bitmap"))
              .arg(int(CRTC_HorizontalDisplayed))
              .arg(int(CRTC_VerticalDisplayed))
              .arg(
                  DebugHex(CRTC_ScreenStartHigh * 256 + CRTC_ScreenStartLow, 4),
                  DebugHex(CRTC_CursorPosHigh * 256 + CRTC_CursorPosLow, 4));
    } else if (device == "u" || device == "s") {
      const auto &via = device == "u" ? UserVIAState : SysVIAState;
      text = tr("%1: ORA %2  ORB %3  DDRA %4  DDRB %5  IFR %6  IER %7")
                 .arg(device == "u" ? tr("User VIA") : tr("System VIA"),
                      byte(via.ora), byte(via.orb), byte(via.ddra),
                      byte(via.ddrb), byte(via.ifr), byte(via.ier));
      text += tr("\nACR %1  PCR %2  SR %3  T1 %4  T2 %5")
                  .arg(byte(via.acr), byte(via.pcr), byte(via.sr))
                  .arg(via.timer1c)
                  .arg(via.timer2c);
    } else if (device == "e") {
      text = tr("Serial: ACIA status %1  Control %2  RX %3  TX %4  DCD %5")
                 .arg(byte(SerialACIA.Status), byte(SerialACIA.Control))
                 .arg(SerialACIA.RxRate)
                 .arg(SerialACIA.TxRate)
                 .arg(int(SerialACIA.DCD));
    } else if (device == "n") {
      if (EconetEnabled) {
        debuggerConsole->appendPlainText(tr("Econet network %1, station %2")
                                             .arg(int(EconetNetworkID))
                                             .arg(int(EconetStationID)));
        DebugEconetState();
        return;
      }
      text = tr("Econet is disabled.");
    } else if (device == "t") {
      if (TubeType != TubeDevice::None) {
        DebugTubeState();
        return;
      }
      text = tr("No second processor is attached.");
    } else if (device == "m") {
      DebugMemoryState();
      return;
    } else if (device == "r") {
      QStringList banks;
      banks.append(
          tr("Selected sideways bank: %1").arg(DebugHex(ROMSEL & 0xf, 1)));
      for (int bank = ROM_BANK_COUNT - 1; bank >= 0; --bank) {
        const auto name =
            RomConfig.GetFileName(MachineType, ROM_BANK_COUNT - bank);
        banks.append(QStringLiteral("%1  %2").arg(
                         DebugHex(bank, 1), QFile::decodeName(name.c_str())) +
                     (RomWritable[bank] ? tr("  (writable)") : QString{}));
        RomInfo rom{};
        if (!ReadRomInfo(bank, &rom))
          continue;
        QStringList details;
        details << QString::fromLatin1(rom.Title);
        details << tr("Version &%1").arg(byte(rom.Version));
        if (rom.VersionStr[0])
          details << QString::fromLatin1(rom.VersionStr);
        if (rom.Flags & RomLanguage)
          details
              << tr("Language entry &%1").arg(DebugHex(rom.LanguageAddr, 4));
        if (rom.Flags & RomService)
          details << tr("Service entry &%1").arg(DebugHex(rom.ServiceAddr, 4));
        banks.append(QStringLiteral("   ") +
                     details.join(QStringLiteral("  |  ")));
      }
      text = banks.join(QLatin1Char('\n'));
    } else {
      text = tr("Usage: state <v: video | u: user VIA | s: system VIA | e: "
                "serial | n: Econet | t: Tube | m: memory | r: ROMs>");
    }
    debuggerConsole->appendPlainText(text);
  }

  // Transfer bytes between a host file and emulated memory.
  void DebugTransferFile(const QStringList &fields) {
    const auto operation = fields.value(1).toLower();
    const int address = DebugNumber(fields.value(2));
    const int count = fields.size() > 3 ? DebugNumber(fields[3]) : 0;
    if ((operation != "r" && operation != "w") || address < 0 ||
        address > 0xffff || count < 0 || count > 0x10000 - address ||
        (operation == "w" && !count)) {
      debuggerConsole->appendPlainText(
          tr("Usage: file r <hex address> [hex count] | file w <hex address> "
             "<hex count>"));
      return;
    }
    if (!paused) {
      debuggerConsole->appendPlainText(
          tr("Break execution before transferring memory."));
      return;
    }

    if (operation == "r") {
      const auto path = QFileDialog::getOpenFileName(
          debuggerDialog.get(), tr("Load Memory From File"));
      if (path.isEmpty())
        return;
      QFile file(path);
      const int limit = count ? count : 0x10000 - address;
      if (!file.open(QIODevice::ReadOnly)) {
        debuggerConsole->appendPlainText(tr("Could not open the input file."));
        return;
      }
      const auto bytes = file.read(count ? count : limit + 1);
      if (bytes.isEmpty() || bytes.size() > limit ||
          file.error() != QFileDevice::NoError ||
          (count && bytes.size() != count)) {
        debuggerConsole->appendPlainText(
            tr("The file does not contain the requested number of bytes or "
               "exceeds available address space."));
        return;
      }
      std::vector<unsigned char *> targets;
      targets.reserve(bytes.size());
      for (int offset = 0; offset < bytes.size(); ++offset) {
        auto *target = DebugWritableHostMemory(address + offset);
        if (!target) {
          debuggerConsole->appendPlainText(tr(
              "The input range includes ROM or I/O. No bytes were written."));
          return;
        }
        targets.push_back(target);
      }
      for (int offset = 0; offset < bytes.size(); ++offset)
        *targets[offset] = static_cast<unsigned char>(bytes[offset]);
      RefreshDebuggerWatches();
      debuggerConsole->appendPlainText(tr("Loaded %1 bytes at &%2.")
                                           .arg(bytes.size())
                                           .arg(DebugHex(address, 4)));
      return;
    }

    QByteArray bytes;
    bytes.reserve(count);
    for (int offset = 0; offset < count; ++offset) {
      unsigned char value;
      if (!DebugReadHostMemory(address + offset, value)) {
        debuggerConsole->appendPlainText(
            tr("The output range includes I/O addresses."));
        return;
      }
      bytes.append(static_cast<char>(value));
    }
    const auto path = QFileDialog::getSaveFileName(debuggerDialog.get(),
                                                   tr("Save Memory To File"));
    if (path.isEmpty())
      return;
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
        !file.commit()) {
      debuggerConsole->appendPlainText(tr("Could not save the memory file."));
      return;
    }
    debuggerConsole->appendPlainText(tr("Saved %1 bytes from &%2.")
                                         .arg(bytes.size())
                                         .arg(DebugHex(address, 4)));
  }

  // Parse a debugger command and dispatch it to the relevant operation.
  void ExecuteDebuggerCommand(const QString &input) {
    const auto fields =
        input.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (fields.isEmpty())
      return;
    const auto command = fields.first().toLower();
    const bool inspectParasite =
        debuggerParasite->isChecked() && TubeType == TubeDevice::Acorn65C02;
    const bool inspectZ80 = debuggerParasite->isChecked() && DebugUsesZ80();
    const int inspectPC = inspectZ80        ? pc
                          : inspectParasite ? TubeProgramCounter
                                            : ProgramCounter;
    auto number = [&](int index, int base, int fallback) {
      return index < fields.size() ? DebugNumber(fields[index], base)
                                   : fallback;
    };
    auto usage = [this](const QString &message) {
      debuggerConsole->appendPlainText(message);
    };
    const bool inspectArm = debuggerParasite->isChecked() && DebugUsesArm();
    if (inspectArm) {
      const QStringList cpuCommands{"over",  "o",    "peek", "m",    "code",
                                    "d",     "goto", "g",    "poke", "c",
                                    "watch", "e",    "file", "f"};
      if (cpuCommands.contains(command)) {
        usage(tr("Clear Parasite to use this command on the host. ARM commands "
                 "are regs, next and bp."));
        return;
      }
    }
    if (command == "help" || command == "?") {
      usage(
          tr("break | regs | next [count] | over | bp <start>[-<end>] [name] | "
             "watch <address> <b|w|d> [name] | peek [address] [count] | code "
             "[address] [count] | "
             "goto <address> | poke <address> <byte> ... | "
             "set <host|parasite|rom|os|breakpoints|endian|decimal|brk> "
             "<on|off> | state <v|u|s|e|n|t|m|r> | "
             "file <r|w> <address> [count] | save [count] | clear"));
    } else if (command == "break" || command == ".") {
      pauseAction->setChecked(!paused);
      if (paused) {
        stepOverAddress = -1;
        DebugPrintSelectedRegisters();
      }
    } else if (command == "regs") {
      DebugPrintSelectedRegisters();
    } else if (command == "next" || command == "n") {
      const int count = number(1, 10, 1);
      if (count < 1 || count > 10000) {
        usage(tr("Enter an instruction count from 1 to 10000."));
        return;
      }
      if (inspectZ80 && TubeType == TubeDevice::TorchZ80 &&
          !IsTorchTubeActive()) {
        usage(tr("The Torch Z80 has not started. Start it from the BBC before "
                 "stepping."));
        return;
      }
      pauseAction->setChecked(true);
      if (inspectParasite || inspectZ80 || inspectArm) {
        pausedAtBreakpoint = false;
        skipBreakpointOnce = false;
        stepOverAddress = -1;
        debuggerDeviceBreak = false;
        skipParasiteAddress = -1;
        if (!host.failed) {
          for (int stepped = 0; stepped < count; ++stepped) {
            if (inspectArm) {
              if (!StepArmTube())
                break;
            } else if (inspectZ80) {
              if (Z80IsHalted()) {
                usage(tr("The Z80 is halted. Continue to let it receive an "
                         "interrupt."));
                break;
              }
              Z80Execute();
            } else {
              Exec65C02Instruction();
            }
            if (ParasiteShouldStop()) {
              skipParasiteAddress = DebugParasitePC();
              break;
            }
          }
        }
        DebugPrintSelectedRegisters();
      } else {
        DebugNext(count);
      }
    } else if (command == "bp" || command == "b" || command == "breakpoint") {
      const auto bounds = fields.value(1).split(QLatin1Char('-'));
      const auto parseAddress = [](QString text) -> int64_t {
        if (text.startsWith('&') || text.startsWith('$'))
          text.remove(0, 1);
        bool ok = false;
        const auto value = text.toUInt(&ok, 16);
        return ok ? static_cast<int64_t>(value) : -1;
      };
      const auto start = parseAddress(bounds.value(0));
      const auto end =
          bounds.size() == 1 ? start : parseAddress(bounds.value(1));
      if (bounds.size() > 2 || start < 0 || end < start ||
          (!inspectArm && end > 0xffff)) {
        usage(tr("Usage: bp <hex start>[-<hex end>] [name]"));
        return;
      }
      const auto range = std::make_pair(static_cast<uint32_t>(start),
                                        static_cast<uint32_t>(end));
      auto &breakpoints = inspectArm        ? ArmBreakpoints()
                          : inspectZ80      ? z80Breakpoints
                          : inspectParasite ? parasiteBreakpoints
                                            : debuggerBreakpoints;
      if (!breakpoints.erase(range))
        breakpoints.emplace(range,
                            QStringList(fields.mid(2)).join(QLatin1Char(' ')));
      RefreshBreakpointList();
    } else if (command == "watch" || command == "e") {
      const int address = number(1, 16, -1);
      const auto size = fields.value(2, QStringLiteral("b")).toLower();
      const int width = size == "b" ? 1 : size == "w" ? 2 : size == "d" ? 4 : 0;
      if (address < 0 || address > 0xffff || !width ||
          address + width > 0x10000) {
        usage(tr("Usage: watch <hex address> <b|w|d> [name]"));
        return;
      }
      const auto existing = debuggerWatches.find(address);
      const auto name = QStringList(fields.mid(3)).join(QLatin1Char(' '));
      if (existing != debuggerWatches.end() &&
          existing->second.first == width &&
          (name.isEmpty() || existing->second.second == name))
        debuggerWatches.erase(existing);
      else
        debuggerWatches[address] = {width, name};
      RefreshDebuggerWatches();
    } else if (command == "peek" || command == "m") {
      const int address = number(1, 16, inspectPC);
      const int count = number(2, 10, 64);
      if (address < 0 || address > 0xffff || count < 1 || count > 4096) {
        usage(tr("Usage: peek [hex address] [count up to 4096]"));
        return;
      }
      DebugPrintMemory(address, std::min(count, 0x10000 - address),
                       inspectParasite || inspectZ80);
    } else if (command == "code" || command == "d") {
      const int address = number(1, 16, inspectPC);
      const int count = number(2, 10, 16);
      if (address < 0 || address > 0xffff || count < 1 || count > 256) {
        usage(tr("Usage: code [hex address] [count up to 256]"));
        return;
      }
      DebugPrintCode(address, count, inspectParasite || inspectZ80);
    } else if (command == "goto" || command == "g") {
      const int address = number(1, 16, -1);
      if (address < 0 || address > 0xffff) {
        usage(tr("Usage: goto <hex address>"));
        return;
      }
      if (!paused) {
        usage(tr("Break execution before changing the program counter."));
        return;
      }
      ProgramCounter = address;
      stepOverAddress = -1;
      pausedAtBreakpoint = false;
      skipBreakpointOnce = false;
      DebugPrintRegisters();
    } else if (command == "poke" || command == "c") {
      const int address = number(1, 16, -1);
      if (address < 0 || address > 0xffff || fields.size() < 3 ||
          fields.size() > 4098) {
        usage(tr("Usage: poke <hex address> <hex byte> [<hex byte> …]"));
        return;
      }
      if (!paused) {
        usage(tr("Break execution before editing memory."));
        return;
      }
      std::vector<std::pair<unsigned char *, unsigned char>> writes;
      for (int index = 2; index < fields.size(); ++index) {
        auto *target = DebugWritableHostMemory(address + index - 2);
        const int value = number(index, 16, -1);
        if (!target || value < 0 || value > 0xff) {
          usage(tr("Use writable RAM addresses and values from 00 to FF."));
          return;
        }
        writes.emplace_back(target, static_cast<unsigned char>(value));
      }
      for (const auto &[target, value] : writes)
        *target = value;
      RefreshDebuggerWatches();
      DebugPrintMemory(address, static_cast<int>(writes.size()));
    } else if (command == "set") {
      QCheckBox *option = nullptr;
      const auto key = fields.value(1).toLower();
      if (key == "host")
        option = debuggerHost;
      else if (key == "parasite")
        option = debuggerParasite;
      else if (key == "rom")
        option = debuggerRom;
      else if (key == "os")
        option = debuggerOs;
      else if (key == "breakpoints")
        option = debuggerBreakpointsEnabled;
      else if (key == "endian")
        option = debuggerBigEndian;
      else if (key == "decimal")
        option = debuggerDecimal;
      else if (key == "brk")
        option = debuggerBreakOnBrk;
      const auto state = fields.value(2).toLower();
      if (!option || !option->isEnabled() ||
          (state != "on" && state != "off")) {
        usage(tr(
            "Usage: set <host|parasite|rom|os|breakpoints|endian|decimal|brk> "
            "<on|off>"));
        return;
      }
      option->setChecked(state == "on");
      RefreshDebuggerWatches();
    } else if (command == "over" || command == "o") {
      DebugStepOver();
    } else if (command == "save" || command == "w") {
      const int count = number(1, 10, 0);
      if (count < 0) {
        usage(tr("Usage: save [number of recent lines]"));
        return;
      }
      SaveDebuggerConsole(count);
    } else if (command == "state" || command == "s") {
      DebugPrintDeviceState(fields.value(1).toLower());
    } else if (command == "file" || command == "f") {
      DebugTransferFile(fields);
    } else if (command == "clear") {
      debuggerConsole->clear();
    } else {
      usage(tr("Unknown command. Type help for the available commands."));
    }
  }

  // Create or show the debugger and connect its controls.
  void ShowDebugger() {
    if (debuggerDialog) {
      debuggerDialog->show();
      UpdateDebuggerTracing();
      debuggerDialog->raise();
      debuggerDialog->activateWindow();
      if (DebugUsesZ80() || DebugUsesArm()) {
        if (debuggerParasite->isChecked())
          DebugPrintSelectedRegisters();
        else
          debuggerConsole->appendPlainText(
              tr("Tick Parasite to inspect the second processor."));
      }
      return;
    }

    debuggerDialog = std::make_unique<QDialog>(this);
    auto *dialog = debuggerDialog.get();
    dialog->setWindowTitle(tr("BeebEm Debugger"));
    dialog->resize(1030, 765);
    auto *layout = new QGridLayout(dialog);
    auto *console = debuggerConsole = new QPlainTextEdit(dialog);
    console->setReadOnly(true);
    console->setLineWrapMode(QPlainTextEdit::NoWrap);
    console->setMaximumBlockCount(3000);
    console->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(console, 0, 0, 1, 2);

    auto *sidebar = new QWidget(dialog);
    auto *right = new QVBoxLayout(sidebar);
    right->setContentsMargins(0, 0, 0, 0);
    auto *run = new QPushButton(paused ? tr("Continue") : tr("Break"), sidebar);
    right->addWidget(run);
    right->addSpacing(10);
    auto *tracing = new QGridLayout;
    right->addLayout(tracing);
    tracing->addWidget(new QLabel(tr("Trace"), sidebar), 0, 1);
    tracing->addWidget(new QLabel(tr("Break"), sidebar), 0, 2);
    struct Row {
      DebugType type;
      QString label;
      bool supported;
    };
    const Row rows[] = {{DebugType::Video, tr("Video"), true},
                        {DebugType::SysVIA, tr("System VIA"), true},
                        {DebugType::UserVIA, tr("User VIA"), true},
                        {DebugType::Tube, tr("Tube"), true},
                        {DebugType::Serial, tr("Serial"), true},
                        {DebugType::Econet, tr("Econet"), true},
                        {DebugType::RemoteServer, tr("RemoteSer"), true},
                        {DebugType::Teletext, tr("Teletext"), true},
                        {DebugType::CMOS, tr("CMOS"), true}};
    int rowIndex = 1;
    for (const auto &row : rows) {
      const auto index = static_cast<unsigned>(row.type);
      tracing->addWidget(new QLabel(row.label, sidebar), rowIndex, 0);
      auto *trace = debuggerTrace[index] = new QCheckBox(sidebar);
      auto *stop = debuggerTraceBreak[index] = new QCheckBox(sidebar);
      trace->setAccessibleName(tr("Trace %1").arg(row.label));
      stop->setAccessibleName(tr("Break on %1").arg(row.label));
      trace->setEnabled(row.supported);
      stop->setEnabled(row.supported);
      tracing->addWidget(trace, rowIndex, 1, Qt::AlignCenter);
      tracing->addWidget(stop, rowIndex, 2, Qt::AlignCenter);
      connect(trace, &QCheckBox::toggled, dialog,
              [this] { UpdateDebuggerTracing(); });
      connect(stop, &QCheckBox::toggled, dialog,
              [this] { UpdateDebuggerTracing(); });
      ++rowIndex;
    }
    debuggerBreakOnBrk = new QCheckBox(sidebar);
    debuggerBreakOnBrk->setAccessibleName(tr("Break on BRK instruction"));
    tracing->addWidget(new QLabel(tr("BRK instruction"), sidebar), rowIndex, 0,
                       1, 2);
    tracing->addWidget(debuggerBreakOnBrk, rowIndex, 2, Qt::AlignCenter);

    auto *attachment = new QGroupBox(tr("Attach debugger to"), sidebar);
    auto *attachmentLayout = new QVBoxLayout(attachment);
    debuggerHost = new QCheckBox(tr("Host"), attachment);
    debuggerHost->setChecked(true);
    attachmentLayout->addWidget(debuggerHost);
    debuggerParasite = new QCheckBox(tr("Parasite"), attachment);
    debuggerParasite->setEnabled(TubeType == TubeDevice::Acorn65C02 ||
                                 DebugUsesZ80() || DebugUsesArm());
    debuggerParasite->setToolTip(
        tr("Use regs, next and bp on the second processor. Z80 and 65C02 also "
           "support peek and code."));
    attachmentLayout->addWidget(debuggerParasite);
    debuggerRom = new QCheckBox(tr("ROM"), attachment);
    debuggerRom->setToolTip(
        tr("Count instructions in &8000–&BFFF when stepping."));
    attachmentLayout->addWidget(debuggerRom);
    debuggerOs = new QCheckBox(tr("OS"), attachment);
    debuggerOs->setToolTip(
        tr("Count instructions in &C000–&FBFF when stepping."));
    attachmentLayout->addWidget(debuggerOs);
    right->addSpacing(10);
    right->addWidget(attachment);
    right->addStretch();
    layout->addWidget(sidebar, 0, 2);

    auto *breakPanel = new QWidget(dialog);
    auto *breakLayout = new QVBoxLayout(breakPanel);
    breakLayout->setContentsMargins(0, 0, 0, 0);
    debuggerBreakpointsEnabled = new QCheckBox(tr("Breakpoints"), breakPanel);
    debuggerBreakpointsEnabled->setChecked(true);
    breakLayout->addWidget(debuggerBreakpointsEnabled);
    debuggerBreakpointList = new QListWidget(breakPanel);
    breakLayout->addWidget(debuggerBreakpointList);
    layout->addWidget(breakPanel, 1, 0);

    auto *watchPanel = new QWidget(dialog);
    auto *watchLayout = new QVBoxLayout(watchPanel);
    watchLayout->setContentsMargins(0, 0, 0, 0);
    watchLayout->addWidget(new QLabel(tr("Watches"), watchPanel));
    debuggerWatchList = new QListWidget(watchPanel);
    watchLayout->addWidget(debuggerWatchList);
    layout->addWidget(watchPanel, 1, 1);
    auto *formats = new QVBoxLayout;
    debuggerBigEndian = new QCheckBox(tr("Big endian"), dialog);
    debuggerDecimal = new QCheckBox(tr("Decimal"), dialog);
    formats->addWidget(debuggerBigEndian);
    formats->addWidget(debuggerDecimal);
    formats->addStretch();
    layout->addLayout(formats, 1, 2);

    auto *command = new DebugCommandLine(dialog);
    command->setAccessibleName(tr("Debugger command"));
    auto *execute = new QPushButton(tr("Execute Command"), dialog);
    execute->setDefault(true);
    run->setAutoDefault(false);
    layout->addWidget(command, 2, 0, 1, 2);
    layout->addWidget(execute, 2, 2);
    layout->setColumnStretch(0, 1);
    layout->setColumnStretch(1, 1);
    layout->setRowStretch(0, 7);
    layout->setRowStretch(1, 3);
    connect(execute, &QPushButton::clicked, dialog, [this, command] {
      command->RememberCommand();
      ExecuteDebuggerCommand(command->text());
      command->selectAll();
      command->setFocus();
    });
    connect(run, &QPushButton::clicked, dialog,
            [this] { ExecuteDebuggerCommand(QStringLiteral("break")); });
    connect(pauseAction, &QAction::toggled, dialog, [this, run](bool on) {
      run->setText(on ? tr("Continue") : tr("Break"));
    });
    connect(debuggerHost, &QCheckBox::toggled, dialog,
            [this] { UpdateDebuggerTracing(); });
    connect(debuggerParasite, &QCheckBox::toggled, dialog,
            [this](bool checked) {
              skipParasiteAddress = -1;
              if (checked && DebugUsesArm()) {
                DebugPrintArmRegisters();
                debuggerConsole->appendPlainText(
                    tr("Enter regs, next, or bp in the command box below."));
              } else if (checked && DebugUsesZ80()) {
                DebugPrintZ80Registers();
                debuggerConsole->appendPlainText(
                    tr("Enter regs, peek, code, next, or bp in the command box "
                       "below."));
              }
            });
    connect(dialog, &QDialog::finished, this, [this] {
      DebugEnabled = false;
      debuggerDeviceBreak = false;
      skipParasiteAddress = -1;
      stepOverAddress = -1;
    });

    DebugInfoOutput = [this](const char *line) {
      debuggerConsole->appendPlainText(QString::fromLocal8Bit(line));
    };
    host.debugTrace = [this](DebugType type, const char *line) {
      if (!DebugEnabled)
        return;
      const auto index = static_cast<unsigned>(type);
      if (index >= debuggerTrace.size())
        return;
      if (debuggerTrace[index] && debuggerTrace[index]->isChecked())
        debuggerConsole->appendPlainText(QString::fromLocal8Bit(line));
      if (debuggerTraceBreak[index] && debuggerTraceBreak[index]->isChecked()) {
        if (!debuggerDeviceBreak)
          debuggerConsole->appendPlainText(
              tr("Device break: %1").arg(QString::fromLocal8Bit(line)));
        debuggerDeviceBreak = true;
      }
    };
    auto *timer = new QTimer(dialog);
    connect(timer, &QTimer::timeout, dialog, [this, dialog] {
      if (dialog->isVisible())
        RefreshDebuggerWatches();
    });
    timer->start(100);
    if (DebugUsesZ80() || DebugUsesArm())
      debuggerParasite->setChecked(true);
    dialog->show();
    command->setFocus();
  }

  // Apply the debugger's trace and break selections to device events.
  void UpdateDebuggerTracing() {
    const auto anyChecked = [](const auto &actions) {
      return std::any_of(actions.begin(), actions.end(),
                         [](const QCheckBox *action) {
                           return action && action->isChecked();
                         });
    };
    DebugEnabled =
        debuggerDialog && debuggerDialog->isVisible() &&
        debuggerHost->isChecked() &&
        (anyChecked(debuggerTrace) || anyChecked(debuggerTraceBreak));
    if (!DebugEnabled)
      debuggerDeviceBreak = false;
  }

  // Bind the guest speed and pause controls.
  void SetupSpeedMenu(QtMenus &menus) {
    auto *group = new QActionGroup(this);
    auto select = [&](const char *id, double multiplier, int fps,
                      bool selected = false) {
      Choice(menus, *group, id, selected, [this, multiplier, fps] {
        speed = multiplier;
        fpsLimit = fps;
        deadline = timing.nsecsElapsed();
      });
    };
    select("IDM_REALTIME", 1.0, 0, true);
    constexpr std::pair<const char *, double> speeds[] = {
        {"IDM_FIXEDSPEED100", 100},   {"IDM_FIXEDSPEED50", 50},
        {"IDM_FIXEDSPEED10", 10},     {"IDM_FIXEDSPEED5", 5},
        {"IDM_FIXEDSPEED2", 2},       {"IDM_FIXEDSPEED1_5", 1.5},
        {"IDM_FIXEDSPEED1_25", 1.25}, {"IDM_FIXEDSPEED1_1", 1.1},
        {"IDM_FIXEDSPEED0_9", 0.9},   {"IDM_FIXEDSPEED0_75", 0.75},
        {"IDM_FIXEDSPEED0_5", 0.5},   {"IDM_FIXEDSPEED0_25", 0.25},
        {"IDM_FIXEDSPEED0_1", 0.1},
    };
    for (const auto &[id, multiplier] : speeds)
      select(id, multiplier, 0);
    select("IDM_50FPS", 0, 50);
    select("IDM_25FPS", 0, 25);
    select("IDM_10FPS", 0, 10);
    select("IDM_5FPS", 0, 5);
    select("IDM_1FPS", 0, 1);
    pauseAction = Toggle(menus, "IDM_PAUSE", false, [this](bool on) {
      paused = on;
      if (!on) {
        skipBreakpointOnce = pausedAtBreakpoint;
        pausedAtBreakpoint = false;
      }
    });
  }

  // Bring the speech device and menu state into line with the selected options.
  void RefreshSpeech(bool showError, bool reset = false) {
    const bool supported =
        MachineType != Model::Master128 && MachineType != Model::MasterET;
    if (!supported || !speechRequested) {
      SpeechStop();
    } else if (!SpeechStarted) {
      auto error = LoadSpeechRomConfig();
      if (error.empty()) {
        SpeechStart();
        if (!SpeechStarted)
          error = "Could not initialise the speech chip.";
      }
      if (!error.empty()) {
        speechRequested = false;
        if (showError)
          QMessageBox::warning(this, tr("BBC Speech System"),
                               QFile::decodeName(error.c_str()));
        else
          statusBar()->showMessage(QFile::decodeName(error.c_str()), 8000);
      }
    } else if (reset) {
      SpeechStart();
    }
    SpeechEnabled = SpeechStarted;
    const QSignalBlocker blocker(speechAction);
    speechAction->setEnabled(supported);
    speechAction->setChecked(SpeechStarted);
  }

  // Clear pending utterances and stop the active speech process.
  void StopHostSpeech() {
    speechText = {};
    hostSpeechQueue.clear();
    if (hostSpeechProcess.state() != QProcess::NotRunning)
      hostSpeechProcess.kill();
  }

  // Start the external speech engine for the next queued utterance.
  void PlayNextHostSpeech() {
    if (hostSpeechProcess.state() != QProcess::NotRunning ||
        hostSpeechQueue.isEmpty())
      return;
    QStringList arguments{"--stdin", "-s", QString::number(hostSpeechRate)};
    if (hostSpeechPunctuationAction->isChecked())
      arguments << "--punct";
    hostSpeechInput = hostSpeechQueue.takeFirst().toUtf8();
    hostSpeechProcess.setProcessEnvironment(HostProcessEnvironment());
    hostSpeechProcess.start(hostSpeechProgram, arguments, QIODevice::ReadWrite);
  }

  // Queue a line of guest text for host speech output.
  void QueueHostSpeech(QString line) {
    line = line.trimmed();
    if (line.isEmpty() || !hostSpeechAction->isChecked())
      return;
    if (hostSpeechQueue.size() >= 24)
      hostSpeechQueue.removeFirst();
    hostSpeechQueue.append(line);
    PlayNextHostSpeech();
  }

  // Apply speech options and update the guest output callback.
  void UpdateHostSpeech() {
    HostVduOutput = {};
    StopHostSpeech();
    if (hostSpeechAction->isChecked() && hostSpeechAutoAction->isChecked()) {
      HostVduOutput = [this](unsigned char value) {
        if (bootDisplay.Active())
          return;
        const auto line = speechText.Consume(value);
        if (!line.empty())
          QueueHostSpeech(QString::fromStdString(line));
      };
    }
  }

  // Bind text-to-speech controls and connect engine completion.
  void SetupHostSpeechMenu(QtMenus &menus) {
    hostSpeechAction =
        Toggle(menus, "IDM_TEXTTOSPEECH_ENABLE", false, [this](bool enabled) {
          if (enabled) {
            hostSpeechProgram = QStandardPaths::findExecutable("espeak-ng");
            if (hostSpeechProgram.isEmpty())
              hostSpeechProgram = QStandardPaths::findExecutable("espeak");
          }
          if (enabled && hostSpeechProgram.isEmpty()) {
            const QSignalBlocker blocker(hostSpeechAction);
            hostSpeechAction->setChecked(false);
            QMessageBox::information(
                this, tr("Text To Speech"),
                tr("Install the Linux speech engine with sudo apt install "
                   "espeak-ng, then enable Text To Speech again."));
          }
          UpdateHostSpeech();
        });
    hostSpeechAutoAction = Toggle(menus, "IDM_TEXTTOSPEECH_AUTO_SPEAK", true,
                                  [this](bool) { UpdateHostSpeech(); });
    hostSpeechPunctuationAction =
        Toggle(menus, "IDM_TEXTTOSPEECH_SPEAK_PUNCTUATION", false, [](bool) {});
    Bind(menus, "IDM_TEXTTOSPEECH_INCREASE_RATE", [this] {
      hostSpeechRate = std::min(350, hostSpeechRate + 15);
      statusBar()->showMessage(
          tr("Speech rate: %1 words per minute").arg(hostSpeechRate), 2500);
    });
    Bind(menus, "IDM_TEXTTOSPEECH_DECREASE_RATE", [this] {
      hostSpeechRate = std::max(80, hostSpeechRate - 15);
      statusBar()->showMessage(
          tr("Speech rate: %1 words per minute").arg(hostSpeechRate), 2500);
    });
    Bind(menus, "IDM_TTS_READ_SCREEN", [this] {
      if (!hostSpeechAction->isChecked()) {
        statusBar()->showMessage(
            tr("Enable Text To Speech to read the screen."), 3000);
        return;
      }
      StopHostSpeech();
      if (!TeletextEnabled) {
        QueueHostSpeech(tr("Screen reading is available in Mode 7."));
        return;
      }
      QStringList rows;
      for (int row = 0; row < CRTC_VerticalDisplayed; ++row) {
        char text[256]{};
        VideoGetText(text, row);
        const auto line = QString::fromLatin1(text).trimmed();
        if (!line.isEmpty())
          rows.append(line);
      }
      QueueHostSpeech(rows.join(QLatin1Char('\n')));
    });
    Bind(menus, "IDM_TTS_STOP", [this] { StopHostSpeech(); });

    hostSpeechProcess.setStandardOutputFile(QProcess::nullDevice());
    hostSpeechProcess.setStandardErrorFile(QProcess::nullDevice());
    connect(&hostSpeechProcess, &QProcess::started, this, [this] {
      hostSpeechProcess.write(hostSpeechInput);
      hostSpeechProcess.closeWriteChannel();
    });
    connect(&hostSpeechProcess, &QProcess::finished, this,
            [this](int, QProcess::ExitStatus) { PlayNextHostSpeech(); });
    connect(&hostSpeechProcess, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
              if (error != QProcess::FailedToStart)
                return;
              hostSpeechAction->setChecked(false);
              statusBar()->showMessage(
                  tr("Could not start the text-to-speech engine."), 5000);
            });
  }

  // Read a notice file and present it in the scrolling text dialog.
  void ShowTextFile(QWidget *parent, const QString &title,
                    const QString &filename, const QString &readError,
                    Qt::ScrollBarPolicy scrollPolicy) {
    const auto path = QDir(QFile::decodeName(host.dataPath.c_str()))
                          .filePath(QStringLiteral("Notices/") + filename);
    QFile file(path);
    ShowTextDialog(parent, title,
                   file.open(QIODevice::ReadOnly)
                       ? QString::fromUtf8(file.readAll())
                       : readError.arg(path),
                   scrollPolicy);
  }

  // Show a read-only text document in a dismissible dialog.
  void ShowTextDialog(QWidget *parent, const QString &title,
                      const QString &content,
                      Qt::ScrollBarPolicy scrollPolicy) {
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    dialog.resize(720, 480);
    auto *layout = new QVBoxLayout(&dialog);
    auto *text = new QPlainTextEdit(&dialog);
    text->setReadOnly(true);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    text->setVerticalScrollBarPolicy(scrollPolicy);
    text->setPlainText(content);
    text->moveCursor(QTextCursor::Start);
    layout->addWidget(text);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(buttons);
    dialog.exec();
  }

  // Display the project copyright and licence notice.
  void ShowCopyrightAndLicence(QWidget *parent) {
    ShowTextFile(parent, tr("Copyright and Licence"), "COPYRIGHT.txt",
                 tr("Could not read the copyright and licence file at %1."),
                 Qt::ScrollBarAlwaysOn);
  }

  // Display project information and open the licence notice on request.
  void ShowAbout() {
    QDialog dialog(this);
    dialog.setWindowTitle(tr("About BeebEmMint"));
    dialog.setMinimumWidth(480);
    auto *layout = new QVBoxLayout(&dialog);
    auto *header = new QHBoxLayout;
    auto *icon = new QLabel(&dialog);
    icon->setPixmap(windowIcon().pixmap(64, 64));
    header->addWidget(icon, 0, Qt::AlignTop);
    auto *details = new QVBoxLayout;
    auto *title = new QLabel(tr("BeebEmMint"), &dialog);
    auto titleFont = title->font();
    titleFont.setPointSize(18);
    titleFont.setBold(true);
    title->setFont(titleFont);
    auto *heading = new QHBoxLayout;
    heading->addWidget(title);
    auto *version = new QLabel(QStringLiteral(BEEBEMMINT_VERSION), &dialog);
    heading->addWidget(version, 1, Qt::AlignRight | Qt::AlignVCenter);
    details->addLayout(heading);
    details->addWidget(new QLabel(
        tr("Linux port of BeebEm %1 by mjd")
            .arg(QStringLiteral(BEEBEM_UPSTREAM_VERSION)), &dialog));
    details->addWidget(
        new QLabel(tr("BBC Micro and Master Series emulator"), &dialog));
    auto *credits = new QLabel(
        tr("Original BeebEm by David Alan Gilbert and contributors."), &dialog);
    credits->setWordWrap(true);
    details->addWidget(credits);
    header->addLayout(details, 1);
    layout->addLayout(header);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, &dialog);
    auto *licence = buttons->addButton(tr("Copyright and Licence…"),
                                       QDialogButtonBox::ActionRole);
    connect(licence, &QPushButton::clicked, &dialog,
            [this, &dialog] { ShowCopyrightAndLicence(&dialog); });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    layout->addWidget(buttons);
    dialog.exec();
  }

  // Bind sound output, volume, effects, and speech options.
  void SetupSoundMenu(QtMenus &menus) {
    SetupHostSpeechMenu(menus);
    speechAction = Toggle(menus, "IDM_SPEECH", false, [this](bool enabled) {
      speechRequested = enabled;
      RefreshSpeech(true);
    });
    auto *output = menus.Action("IDM_SOUNDONOFF");
    output->setCheckable(true);
    output->setChecked(SoundEnabled);
    connect(output, &QAction::triggered, this, [output](bool on) {
      if (on && SDL_InitSubSystem(SDL_INIT_AUDIO))
        SoundInit();
      else
        SoundReset();
      if (Music5000Enabled)
        Music5000SetOutput(SoundEnabled);
      output->setChecked(SoundEnabled);
    });
    Toggle(menus, "IDM_SOUNDCHIP", SoundChipEnabled,
           [](bool on) { SoundChipEnabled = on; });
    Toggle(menus, "IDM_SFX_RELAY", RelaySoundEnabled,
           [](bool on) { RelaySoundEnabled = on; });
    Toggle(menus, "IDM_PART_SAMPLES", PartSamples,
           [](bool on) { PartSamples = on; });
    Toggle(menus, "IDM_EXPVOLUME", SoundExponentialVolume,
           [](bool on) { SoundExponentialVolume = on; });

    auto *rates = new QActionGroup(this);
    constexpr std::pair<const char *, unsigned> rateItems[] = {
        {"IDM_44100KHZ", 44100},
        {"IDM_22050KHZ", 22050},
        {"IDM_11025KHZ", 11025},
    };
    for (const auto &[id, hz] : rateItems) {
      Choice(menus, *rates, id, SoundSampleRate == hz, [hz, output] {
        const bool active = SoundEnabled;
        if (active)
          SoundReset();
        SoundSampleRate = hz;
        if (active)
          SoundInit();
        output->setChecked(SoundEnabled);
      });
    }

    auto *volumes = new QActionGroup(this);
    constexpr std::pair<const char *, int> volumeItems[] = {
        {"IDM_FULLVOLUME", 100},
        {"IDM_HIGHVOLUME", 75},
        {"IDM_MEDIUMVOLUME", 50},
        {"IDM_LOWVOLUME", 25},
    };
    for (const auto &[id, level] : volumeItems)
      Choice(menus, *volumes, id, SoundVolume == level,
             [level] { SoundVolume = level; });
  }

  // Connect screenshot actions and their output options.
  void SetupCaptureMenu(QtMenus &menus) {
    auto *resolutions = new QActionGroup(this);
    struct Resolution {
      const char *id;
      QSize size;
    };
    const Resolution items[] = {{"IDM_CAPTURERES_DISPLAY", {}},
                                {"IDM_CAPTURERES_1280", {1280, 1024}},
                                {"IDM_CAPTURERES_640", {640, 512}},
                                {"IDM_CAPTURERES_320", {320, 256}}};
    for (const auto &item : items)
      Choice(menus, *resolutions, item.id, item.size.isEmpty(),
             [this, item] { captureSize = item.size; });

    auto *formats = new QActionGroup(this);
    const std::pair<const char *, const char *> formatItems[] = {
        {"IDM_CAPTUREBMP", "bmp"},
        {"IDM_CAPTUREJPEG", "jpeg"},
        {"IDM_CAPTUREGIF", "gif"},
        {"IDM_CAPTUREPNG", "png"},
    };
    savedChoices.emplace_back(QStringLiteral("capture/format"), formats);
    const auto supported = QImageWriter::supportedImageFormats();
    for (const auto &[id, format] : formatItems) {
      if (supported.contains(format))
        Choice(menus, *formats, id, captureFormat == format,
               [this, format] { captureFormat = format; });
    }
    Bind(menus, "IDM_CAPTURESCREEN", [this] {
      const QImage image = captureSize.isEmpty()
                               ? screen->grab().toImage()
                               : screen->RenderScreen(captureSize);
      if (image.isNull())
        return;
      QFileDialog dialog(
          this, tr("Capture Screen"), {},
          tr("Image (*.%1)").arg(QString::fromLatin1(captureFormat)));
      dialog.setAcceptMode(QFileDialog::AcceptSave);
      dialog.setDefaultSuffix(QString::fromLatin1(captureFormat));
      if (dialog.exec() != QDialog::Accepted ||
          dialog.selectedFiles().isEmpty())
        return;
      QSaveFile file(dialog.selectedFiles().front());
      if (!file.open(QIODevice::WriteOnly) ||
          !image.save(&file, captureFormat.constData()) || !file.commit())
        QMessageBox::warning(this, tr("Capture Screen"),
                             tr("Could not save the image."));
    });
  }

  // Create the recording actions and connect the encoder process.
  void SetupVideoCaptureMenu(QtMenus &menus) {
    videoStart = menus.Action("IDM_CAPTUREVIDEO");
    videoEnd = menus.Action("IDM_ENDVIDEO");
    connect(videoStart, &QAction::triggered, this,
            [this] { StartVideoCapture(); });
    connect(videoEnd, &QAction::triggered, this, [this] { EndVideoCapture(); });

    videoResolutions = new QActionGroup(this);
    Choice(menus, *videoResolutions, "IDM_VIDEORES1", true,
           [this] { configuredVideoSize = {}; });
    Choice(menus, *videoResolutions, "IDM_VIDEORES2", false,
           [this] { configuredVideoSize = QSize(640, 512); });
    Choice(menus, *videoResolutions, "IDM_VIDEORES3", false,
           [this] { configuredVideoSize = QSize(320, 256); });
    videoSkips = new QActionGroup(this);
    const char *skipIds[] = {"IDM_VIDEOSKIP0", "IDM_VIDEOSKIP1",
                             "IDM_VIDEOSKIP2", "IDM_VIDEOSKIP3",
                             "IDM_VIDEOSKIP4", "IDM_VIDEOSKIP5"};
    for (int skip = 0; skip < 6; ++skip)
      Choice(menus, *videoSkips, skipIds[skip], skip == 0,
             [this, skip] { videoFrameSkip = skip; });
    savedChoices.emplace_back(QStringLiteral("capture/videoResolution"),
                              videoResolutions);
    savedChoices.emplace_back(QStringLiteral("capture/videoSkip"), videoSkips);

    videoEndTimeout.setSingleShot(true);
    connect(&videoEndTimeout, &QTimer::timeout, this, [this] {
      if (!videoMuxOutput)
        videoFailure = tr("The video encoder did not finish in time.");
      videoEncoder.kill();
    });
    connect(&videoEncoder, &QProcess::readyReadStandardError, this, [this] {
      videoEncoderError += videoEncoder.readAllStandardError();
      if (videoEncoderError.size() > 8192)
        videoEncoderError = videoEncoderError.right(8192);
    });
    connect(&videoEncoder, &QProcess::finished, this,
            [this](int code, QProcess::ExitStatus status) {
              FinishVideoCapture(code == 0 && status == QProcess::NormalExit);
            });
    connect(&videoEncoder, &QProcess::errorOccurred, this,
            [this](QProcess::ProcessError error) {
              if (error == QProcess::FailedToStart) {
                if (!videoMuxOutput)
                  videoFailure = videoEncoder.errorString();
                FinishVideoCapture(false);
              }
            });
    UpdateVideoActions();
  }

  // Enable capture actions appropriate to the current recording phase.
  void UpdateVideoActions() {
    const bool active = bool(videoOutput);
    videoStart->setEnabled(!active);
    videoEnd->setEnabled(active && !videoFinalizing);
    videoResolutions->setEnabled(!active);
    videoSkips->setEnabled(!active);
    const bool allowAudioChanges = !videoAudio;
    for (const auto *id :
         {"IDM_SOUNDONOFF", "IDM_44100KHZ", "IDM_22050KHZ", "IDM_11025KHZ"}) {
      if (auto *action = findChild<QAction *>(QString::fromLatin1(id)))
        action->setEnabled(allowAudioChanges);
    }
  }

  // Set up capture files and start the video encoder.
  void StartVideoCapture() {
    const auto encoderPath =
        QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (encoderPath.isEmpty()) {
      QMessageBox::warning(this, tr("Capture Video"),
                           tr("Install FFmpeg to capture video."));
      return;
    }
    QFileDialog chooser(this, tr("Capture Video"), {},
                        tr("Matroska video (*.mkv)"));
    chooser.setAcceptMode(QFileDialog::AcceptSave);
    chooser.setDefaultSuffix("mkv");
    if (chooser.exec() != QDialog::Accepted)
      return;
    videoDestination = chooser.selectedFiles().front();
    const QDir directory = QFileInfo(videoDestination).absoluteDir();
    auto temporary = std::make_unique<QTemporaryFile>(
        directory.filePath(".beebemmint-XXXXXX"));
    if (!temporary->open()) {
      QMessageBox::warning(
          this, tr("Capture Video"),
          tr("Could not create a temporary video file in this folder."));
      return;
    }
    temporary->close();

    videoSize = configuredVideoSize.isEmpty() ? screen->VisibleScreenSize()
                                              : configuredVideoSize;
    if (videoSize.width() > 3840 || videoSize.height() > 2160)
      videoSize.scale(QSize(3840, 2160), Qt::KeepAspectRatio);
    if (videoSize.isEmpty())
      return;

    videoOutput = std::move(temporary);
    videoEncoderPath = encoderPath;
    videoAudioUnavailable = false;
    if (SoundEnabled) {
      auto audio = std::make_unique<QTemporaryFile>(
          directory.filePath(".beebemmint-audio-XXXXXX"));
      if (audio->open()) {
        videoAudio = std::move(audio);
        videoAudioRate = SoundSampleRate;
        host.captureAudio = [this](const unsigned char *data, int size,
                                   unsigned rate) {
          if (!videoAudio || videoFinalizing || !videoWrittenFrames ||
              videoAudioUnavailable)
            return;
          if (rate != videoAudioRate ||
              videoAudio->write(reinterpret_cast<const char *>(data), size) !=
                  size)
            videoAudioUnavailable = true;
        };
      } else {
        videoAudioUnavailable = true;
      }
    }
    videoSeenFrames = 0;
    videoWrittenFrames = 0;
    videoFinalizing = false;
    videoTruncated = false;
    videoFailure.clear();
    videoEncoderError.clear();
    const auto dimensions =
        QStringLiteral("%1x%2").arg(videoSize.width()).arg(videoSize.height());
    const auto rate = QStringLiteral("50/%1").arg(videoFrameSkip + 1);
    const QStringList arguments = {"-hide_banner",
                                   "-loglevel",
                                   "error",
                                   "-nostdin",
                                   "-y",
                                   "-f",
                                   "rawvideo",
                                   "-pixel_format",
                                   "rgb0",
                                   "-video_size",
                                   dimensions,
                                   "-framerate",
                                   rate,
                                   "-i",
                                   "pipe:0",
                                   "-an",
                                   "-c:v",
                                   "ffv1",
                                   "-f",
                                   "matroska",
                                   videoOutput->fileName()};
    UpdateVideoActions();
    videoEncoder.setProcessEnvironment(HostProcessEnvironment());
    videoEncoder.start(encoderPath, arguments, QIODevice::ReadWrite);
    if (videoOutput)
      statusBar()->showMessage(
          tr("Capturing video. Choose File → End Video to finish."), 5000);
  }

  // Send an emulated video frame to the encoder while recording.
  void CaptureVideoFrame(const unsigned *pixels, int width, int height) {
    if (!videoOutput || videoFinalizing ||
        videoEncoder.state() != QProcess::Running)
      return;
    if (videoSeenFrames++ % (videoFrameSkip + 1) != 0)
      return;
    constexpr qint64 maxQueued = 32 * 1024 * 1024;
    if (videoEncoder.bytesToWrite() > maxQueued) {
      videoTruncated = true;
      EndVideoCapture();
      return;
    }
    const QImage frame(reinterpret_cast<const uchar *>(pixels), width, height,
                       BEEBEM_BITMAP_WIDTH * sizeof(unsigned),
                       QImage::Format_RGB32);
    const auto rgb =
        frame.scaled(videoSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
            .convertToFormat(QImage::Format_RGBX8888);
    if (rgb.isNull() ||
        videoEncoder.write(reinterpret_cast<const char *>(rgb.constBits()),
                           rgb.sizeInBytes()) != rgb.sizeInBytes()) {
      videoFailure = tr("Could not send a complete frame to the encoder.");
      EndVideoCapture();
      return;
    }
    ++videoWrittenFrames;
  }

  // Close the encoder input and wait for recording finalisation.
  void EndVideoCapture() {
    if (!videoOutput || videoFinalizing)
      return;
    videoFinalizing = true;
    UpdateVideoActions();
    videoEndTimeout.start(15000);
    videoEncoder.closeWriteChannel();
    statusBar()->showMessage(tr("Finishing video…"), 5000);
  }

  // Join the captured audio and video in a temporary output before publishing the recording.
  bool StartVideoAudioMux() {
    if (!videoAudio || videoAudioUnavailable)
      return false;
    if (!videoAudio->flush() || videoAudio->size() == 0) {
      videoAudioUnavailable = true;
      return false;
    }
    videoAudio->close();
    auto output = std::make_unique<QTemporaryFile>(
        QFileInfo(videoDestination)
            .absoluteDir()
            .filePath(".beebemmint-av-XXXXXX"));
    if (!output->open()) {
      videoAudioUnavailable = true;
      return false;
    }
    output->close();
    videoMuxOutput = std::move(output);
    const QStringList arguments = {"-hide_banner",
                                   "-loglevel",
                                   "error",
                                   "-nostdin",
                                   "-y",
                                   "-i",
                                   videoOutput->fileName(),
                                   "-f",
                                   "u8",
                                   "-ar",
                                   QString::number(videoAudioRate),
                                   "-ac",
                                   "1",
                                   "-i",
                                   videoAudio->fileName(),
                                   "-map",
                                   "0:v:0",
                                   "-map",
                                   "1:a:0",
                                   "-c:v",
                                   "copy",
                                   "-c:a",
                                   "flac",
                                   "-af",
                                   "apad",
                                   "-shortest",
                                   "-f",
                                   "matroska",
                                   videoMuxOutput->fileName()};
    videoFinalizing = true;
    videoEndTimeout.start(120000);
    videoEncoder.setProcessEnvironment(HostProcessEnvironment());
    videoEncoder.start(videoEncoderPath, arguments, QIODevice::ReadOnly);
    statusBar()->showMessage(tr("Adding audio to the video…"), 5000);
    return true;
  }

  // Handle encoder completion and publish or clean up the capture files.
  void FinishVideoCapture(bool encoded) {
    if (!videoOutput)
      return;
    videoEndTimeout.stop();
    videoEncoderError += videoEncoder.readAllStandardError();
    host.captureAudio = {};
    const bool addingAudio = bool(videoMuxOutput);
    if (!addingAudio && encoded && videoWrittenFrames > 0 &&
        videoFailure.isEmpty() && StartVideoAudioMux())
      return;
    if (addingAudio && !encoded)
      videoAudioUnavailable = true;
    const auto temporary =
        QFile::encodeName(addingAudio && encoded ? videoMuxOutput->fileName()
                                                 : videoOutput->fileName());
    if (addingAudio)
      encoded =
          true; // Preserve the already encoded video if adding audio fails.
    const auto path = QFile::encodeName(videoDestination);
    const bool saved =
        encoded && videoWrittenFrames > 0 && videoFailure.isEmpty() &&
        std::rename(temporary.constData(), path.constData()) == 0;
    videoOutput.reset();
    videoMuxOutput.reset();
    videoAudio.reset();
    videoFinalizing = false;
    UpdateVideoActions();
    if (saved) {
      statusBar()->showMessage(
          videoTruncated
              ? tr("The encoder could not keep up. Partial video saved to %1.")
                    .arg(videoDestination)
          : videoAudioUnavailable
              ? tr("Video saved without audio to %1.").arg(videoDestination)
              : tr("Video saved to %1.").arg(videoDestination),
          8000);
    } else {
      auto reason = videoFailure;
      if (reason.isEmpty())
        reason = QString::fromLocal8Bit(videoEncoderError).trimmed();
      if (reason.isEmpty())
        reason = videoWrittenFrames == 0 ? tr("No frames were recorded.")
                                         : tr("Could not save the video file.");
      QMessageBox::warning(this, tr("Capture Video"), reason);
    }
    if (closeAfterVideo) {
      closeAfterVideo = false;
      QTimer::singleShot(0, this, [this] { close(); });
    }
  }

  // Report a save-state result and refresh controls after a successful restore.
  void StateResult(const QString &error, bool loading) {
    if (!error.isEmpty()) {
      QMessageBox::warning(this, loading ? tr("Load State") : tr("Save State"),
                           error);
    } else {
      if (loading) {
        stepOverAddress = -1;
        skipParasiteAddress = -1;
        RevealBootScreen();
        bootBannerText.clear();
        CancelPaste();
        keyboard.Release();
        UpdateModelControls();
        RefreshSpeech(false, true);
        StopHostSpeech();
        const QSignalBlocker musicBlocker(music5000Action);
        music5000Action->setChecked(Music5000Enabled);
        UpdateJimRamActions();
        tape.Refresh();
        UpdateTubeMenu();
        RefreshWritableRomActions();
        deadline = timing.nsecsElapsed();
      }
      statusBar()->showMessage(loading ? tr("State loaded") : tr("State saved"),
                               2500);
    }
    screen->setFocus();
  }

  // Prompt for a snapshot path and save or restore the machine.
  void ChooseState(bool save) {
    QFileDialog dialog(this, save ? tr("Save State") : tr("Load State"),
                       !stateFolder.isEmpty() && QDir(stateFolder).exists()
                           ? stateFolder
                           : (QDir(QuickStateDirectory()).exists()
                                  ? QuickStateDirectory()
                                  : QDir::homePath()),
                       save ? tr("UEF state files (*.uefstate)")
                            : tr("UEF state files (*.uefstate *.uef)"));
    dialog.setAcceptMode(save ? QFileDialog::AcceptSave
                              : QFileDialog::AcceptOpen);
    dialog.setFileMode(save ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
    if (save)
      dialog.setDefaultSuffix("uefstate");
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
      return;
    const auto path = dialog.selectedFiles().front();
    if (!save && !tape.ConfirmReplace())
      return;
    const auto error = save ? SaveMachineState(path) : LoadMachineState(path);
    if (error.isEmpty())
      stateFolder = QFileInfo(path).absolutePath();
    StateResult(error, !save);
  }

  // Show quick-save metadata and restore the selected file through the normal state loader.
  void BrowseSaveStates() {
    const QDir quickDirectory(QuickStateDirectory());
    QDir namedDirectory(!stateFolder.isEmpty() && QDir(stateFolder).exists()
                           ? stateFolder : quickDirectory.absolutePath());
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Browse Save States"));
    dialog.resize(800, 340);
    auto *layout = new QVBoxLayout(&dialog);
    auto *folderRow = new QHBoxLayout;
    auto *folderLabel = new QLabel(&dialog);
    folderLabel->setTextFormat(Qt::PlainText);
    folderLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    folderLabel->setWordWrap(true);
    auto *chooseFolder = new QPushButton(tr("Choose Folder…"), &dialog);
    folderRow->addWidget(folderLabel, 1);
    folderRow->addWidget(chooseFolder);
    layout->addLayout(folderRow);
    auto *empty = new QLabel(tr("No save states found in these folders."), &dialog);
    layout->addWidget(empty);
    auto *table = new QTableWidget(0, 4, &dialog);
    table->setHorizontalHeaderLabels({tr("Save"), tr("Modified"), tr("BBC model"), tr("Mounted media")});
    table->verticalHeader()->hide();
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    layout->addWidget(table);

    const auto add = [&](const QFileInfo &file, const QString &slot, bool named) {
      if (!file.isFile()) return;
      const auto preview = PreviewMachineState(file.absoluteFilePath());
      // Legacy .uef files can be tape images. Show only recognisable states.
      if (named && file.suffix().compare("uef", Qt::CaseInsensitive) == 0 &&
          preview.model.isEmpty())
        return;
      const int row = table->rowCount();
      table->insertRow(row);
      auto *name = new QTableWidgetItem(slot);
      name->setData(Qt::UserRole, file.absoluteFilePath());
      name->setToolTip(file.absoluteFilePath());
      table->setItem(row, 0, name);
      table->setItem(row, 1, new QTableWidgetItem(QLocale().toString(file.lastModified(), QLocale::ShortFormat)));
      table->setItem(row, 2, new QTableWidgetItem(preview.model.isEmpty() ? tr("Preview unavailable") : preview.model));
      const auto media = preview.media.isEmpty()
          ? (preview.model.isEmpty() ? QString() : tr("None"))
          : preview.media.join(QStringLiteral("; "));
      auto *mediaItem = new QTableWidgetItem(media);
      mediaItem->setToolTip(media);
      table->setItem(row, 3, mediaItem);
    };
    const auto populate = [&] {
      table->setRowCount(0);
      folderLabel->setText(tr("Named saves in %1").arg(namedDirectory.absolutePath()));
      QStringList quickPaths;
      const auto addQuick = [&](const QString &filename, const QString &slot) {
        const QFileInfo file(quickDirectory.filePath(filename));
        if (!file.isFile()) return;
        quickPaths.append(file.canonicalFilePath());
        add(file, slot, false);
      };
      addQuick(QStringLiteral("quicksave.uefstate"), tr("Quick save"));
      for (int slot = 9; slot >= 1; --slot)
        addQuick(QStringLiteral("quicksave%1.uefstate").arg(slot), tr("Backup %1").arg(slot));
      addQuick(QStringLiteral("quicksave.uef"), tr("Legacy quick save"));

      for (const auto &file : namedDirectory.entryInfoList(
               {"*.uefstate", "*.uef"}, QDir::Files | QDir::Readable, QDir::Time)) {
        if (!quickPaths.contains(file.canonicalFilePath()))
          add(file, file.fileName(), true);
      }
      empty->setVisible(table->rowCount() == 0);
      if (table->rowCount() > 0) table->selectRow(0);
    };
    connect(chooseFolder, &QPushButton::clicked, &dialog, [&] {
      const auto folder = QFileDialog::getExistingDirectory(
          &dialog, tr("Choose Save State Folder"), namedDirectory.absolutePath());
      if (folder.isEmpty()) return;
      namedDirectory.setPath(folder);
      populate();
    });
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto *restore = buttons->addButton(tr("Restore"), QDialogButtonBox::AcceptRole);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(table, &QTableWidget::itemSelectionChanged, &dialog,
            [table, restore] { restore->setEnabled(!table->selectedItems().isEmpty()); });
    populate();
    restore->setEnabled(!table->selectedItems().isEmpty());
    if (dialog.exec() != QDialog::Accepted)
      return;
    const auto *selected = table->item(table->currentRow(), 0);
    if (selected && tape.ConfirmReplace()) {
      const auto path = selected->data(Qt::UserRole).toString();
      const auto error = LoadMachineState(path);
      if (error.isEmpty())
        stateFolder = QFileInfo(path).absolutePath();
      StateResult(error, true);
    }
  }

  // Save the current machine in the quick-save slot.
  void SaveQuick() {
    StateResult(SaveQuickState(QuickStateDirectory()), false);
  }

  // Restore the machine from the quick-save slot.
  void RestoreQuick() {
    if (!tape.ConfirmReplace())
      return;
    StateResult(LoadQuickState(QuickStateDirectory()), true);
  }

  // Choose host files to copy into the selected DFS disc slot.
  void ChooseImport(int slot) {
    const auto files = QFileDialog::getOpenFileNames(
        this, tr("Import Files to Disc %1").arg(slot), {},
        tr("All files (*);;BeebEm INF files (*.inf *.INF)"));
    if (files.isEmpty())
      return;
    const auto error = ImportDFSFiles(host, slot, files);
    if (!error.isEmpty())
      QMessageBox::warning(this, tr("Import Files to Disc"), error);
    else
      statusBar()->showMessage(tr("Files imported to disc %1").arg(slot), 2500);
    UpdateDrive(slot % 2);
    screen->setFocus();
  }

  // Choose DFS catalogue entries and export them to the host.
  void ChooseExport(int slot) {
    DFS_DISC_CATALOGUE catalogue{};
    const auto error = ReadDFSCatalogue(slot, catalogue);
    if (!error.isEmpty()) {
      QMessageBox::warning(this, tr("Export Files from Disc"), error);
      return;
    }
    if (catalogue.numFiles == 0) {
      QMessageBox::information(this, tr("Export Files from Disc"),
                               tr("Disc %1 has no files.").arg(slot));
      return;
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("Export Files from Disc %1").arg(slot));
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(tr("Select the files to export.")));
    auto *list = new QListWidget;
    list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    for (int i = 0; i < catalogue.numFiles; ++i) {
      const auto &file = catalogue.fileAttrs[i];
      const auto label = QStringLiteral("%1.%2    %3 bytes")
                             .arg(QChar::fromLatin1(file.directory))
                             .arg(QString::fromLatin1(file.filename))
                             .arg(file.length);
      list->addItem(label);
    }
    layout->addWidget(list);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel);
    auto *exportButton =
        buttons->addButton(tr("Export Files"), QDialogButtonBox::AcceptRole);
    exportButton->setEnabled(false);
    connect(list, &QListWidget::itemSelectionChanged, &dialog,
            [list, exportButton] {
              exportButton->setEnabled(!list->selectedItems().isEmpty());
            });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(390, 340);
    if (dialog.exec() != QDialog::Accepted)
      return;

    QList<int> entries;
    for (auto *item : list->selectedItems())
      entries.append(list->row(item));
    const auto folder =
        QFileDialog::getExistingDirectory(this, tr("Export Files to Folder"));
    if (folder.isEmpty())
      return;
    const auto failure = ExportDFSFiles(slot, catalogue, entries, folder);
    if (!failure.isEmpty())
      QMessageBox::warning(this, tr("Export Files from Disc"), failure);
    else
      statusBar()->showMessage(tr("Files exported from disc %1").arg(slot),
                               2500);
    screen->setFocus();
  }

  // Choose the format and path of a new floppy image.
  void ChooseNewDisc(int drive) {
    struct ImageFormat {
      QString label;
      QString suffix;
      int adfsTracks;
    };
    const ImageFormat formats[] = {
        {tr("Single Sided Disc (*.ssd)"), "ssd", 0},
        {tr("Double Sided Disc (*.dsd)"), "dsd", 0},
        {tr("ADFS S (40 tracks) (*.adf)"), "adf", 40},
        {tr("ADFS M (80 tracks) (*.adf)"), "adf", 80},
        {tr("ADFS L (160 tracks) (*.adl)"), "adl", 160},
    };
    QStringList filters;
    for (const auto &format : formats) {
      if (!format.adfsTracks || UsesWd1770(MachineType))
        filters.append(format.label);
    }
    const auto formatFor = [&](const QString &label) -> const ImageFormat & {
      for (const auto &format : formats) {
        if (format.label == label)
          return format;
      }
      return formats[0];
    };
    QFileDialog dialog(this, tr("New Disc %1").arg(drive));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    if (!discFolder.isEmpty() && QDir(discFolder).exists())
      dialog.setDirectory(discFolder);
    dialog.setNameFilters(filters);
    dialog.setDefaultSuffix(formats[0].suffix);
    dialog.setOption(QFileDialog::DontConfirmOverwrite);
    connect(&dialog, &QFileDialog::filterSelected, &dialog,
            [&](const QString &selected) {
              dialog.setDefaultSuffix(formatFor(selected).suffix);
            });
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().isEmpty())
      return;
    const auto path = dialog.selectedFiles().front();
    const auto error = CreateDiscImage(
        host, path, drive, formatFor(dialog.selectedNameFilter()).adfsTracks);
    if (error.isEmpty())
      discFolder = QFileInfo(path).absolutePath();
    if (!error.isEmpty())
      QMessageBox::warning(this, tr("New Disc"), error);
    UpdateDrive(drive);
    screen->setFocus();
  }

  // Open a loose disc or an exact member of a ZIP archive.
  bool OpenDiscSource(const QString &path, int drive, bool boot, QString &error,
                      ZipMediaMember member = {}) {
    if (QFileInfo(path).suffix().compare("zip", Qt::CaseInsensitive) == 0) {
      QString image;
      auto storage = ChooseZipMedia(*this, path, false, image, error, &member);
      return storage && OpenMedia(image, drive, boot, error, std::move(storage), path, member);
    }
    if (MediaTypeForPath(path) != MediaType::Disc) {
      error = tr("Choose a disc image or ZIP archive.");
      return false;
    }
    return OpenMedia(path, drive, boot, error);
  }

  // Persist the last ten successful disc and tape selections.
  void RememberMedia(const QString &path, const ZipMediaMember &member,
                     bool isTape, int drive, bool boot) {
    if (!preferencesEnabled)
      return;
    const auto absolute = QFileInfo(path).absoluteFilePath();
    recentMedia.erase(std::remove_if(recentMedia.begin(), recentMedia.end(),
        [&](const QVariant &entry) {
          const auto old = entry.toMap();
          return old.value("path").toString() == absolute &&
                 old.value("member").toString() == member.name &&
                 old.value("index").toInt() == member.index &&
                 old.value("drive").toInt() == drive &&
                 old.value("tape").toBool() == isTape;
        }), recentMedia.end());
    recentMedia.prepend(QVariantMap{{"path", absolute}, {"member", member.name},
        {"index", member.index}, {"tape", isTape}, {"drive", drive}, {"boot", boot}});
    if (recentMedia.size() > 10) recentMedia.removeLast();
    QSettings("BeebEmMint", "BeebEmMint").setValue("media/recent", recentMedia);
  }

  // Build the menu from current history when opened, preserving the original drive and boot mode.
  void PopulateRecentMedia() {
    recentMediaMenu->clear();
    for (const auto &entry : recentMedia) {
      const auto fields = entry.toMap();
      const auto path = fields.value("path").toString();
      const ZipMediaMember member{fields.value("member").toString(), fields.value("index", -1).toInt()};
      const bool isTape = fields.value("tape").toBool();
      const int drive = fields.value("drive").toInt();
      const bool boot = fields.value("boot").toBool();
      if (path.isEmpty() || (drive != 0 && drive != 1)) continue;
      auto label = QFileInfo(path).fileName();
      if (!member.name.isEmpty())
        label += QStringLiteral(" / ") + member.name;
      const auto operation = isTape ? tr("Tape") : boot ? tr("Shift Boot") : tr("Drive %1").arg(drive);
      label = tr("%1 — %2").arg(operation, label);
      auto *action = recentMediaMenu->addAction(label.replace('&', "&&"));
      action->setToolTip(path);
      connect(action, &QAction::triggered, this, [this, path, member, isTape, drive, boot] {
        QString error;
        if (isTape) {
          auto selected = member;
          tape.Open(path, error, &selected);
        } else {
          OpenDiscSource(path, drive, boot, error, member);
        }
        if (!error.isEmpty())
          QMessageBox::warning(this, tr("Recent Media"), error);
      });
    }
    if (recentMediaMenu->isEmpty()) {
      recentMediaMenu->addAction(tr("No recent media"))->setEnabled(false);
      return;
    }
    recentMediaMenu->addSeparator();
    auto *clear = recentMediaMenu->addAction(tr("Clear Recent Media"));
    connect(clear, &QAction::triggered, this, [this] {
      recentMedia.clear();
      QSettings("BeebEmMint", "BeebEmMint").remove("media/recent");
    });
  }

  // Describe the active hardware for both the menu-bar tooltip and diagnostics.
  QStringList HardwareSummary() const {
    const auto onOff = [this](bool enabled) { return enabled ? tr("On") : tr("Off"); };
    const QStringList tubes{tr("None"), tr("Acorn 65C02"), tr("Master 512"),
        tr("Acorn Z80"), tr("Torch Z80"), tr("Acorn ARM"), tr("Sprow ARM")};
    auto floppy = tr("None");
    if (MachineType != Model::MasterET && Disc8271Enabled && NativeFDC)
      floppy = tr("8271");
    else if (MachineType != Model::MasterET && Disc1770Enabled && !NativeFDC) {
      floppy = tr("WD1770");
      if (MachineType == Model::B) {
        const QStringList boards{QString(), tr("Acorn"), tr("Watford"), tr("Opus")};
        const auto board = boards.value(static_cast<int>(ModelBFloppyController));
        if (!board.isEmpty())
          floppy = tr("%1 WD1770").arg(board);
      }
    }
    auto hardDrive = tr("None");
    if (IDEDriveEnabled)
      hardDrive = tr("IDE");
    else if (SCSIDriveEnabled)
      hardDrive = SASIHasImage() ? tr("SCSI / Torch SASI") : tr("SCSI");
    return {
        tr("BBC model: %1").arg(QString::fromLatin1(GetModelName(MachineType))),
        tr("Second processor: %1").arg(tubes.value(static_cast<int>(TubeType), tr("Unknown"))),
        tr("Floppy controller: %1").arg(floppy),
        tr("Hard drive interface: %1").arg(hardDrive),
        tr("JIM RAM: %1").arg(QStringList{tr("Off"), tr("64 KB"), tr("16 MB"), tr("4 GB")}
                               .value(static_cast<int>(JimRam::Active))),
        tr("Music 5000: %1").arg(onOff(Music5000Enabled)),
        tr("Econet: %1").arg(onOff(EconetEnabled)),
        tr("AMX mouse: %1").arg(onOff(AMXMouseEnabled))};
  }

  // Copy version and runtime configuration for troubleshooting without including file paths.
  void CopyDiagnostics() {
    const auto *audioDriver = SDL_GetCurrentAudioDriver();
    const int sdlVersion = SDL_GetVersion();
    const auto platform = QApplication::platformName();
    auto displayBackend = platform;
    if (platform == QStringLiteral("xcb"))
      displayBackend = tr("X11 (Qt xcb)");
    else if (platform.startsWith(QStringLiteral("wayland")))
      displayBackend = tr("Wayland (Qt %1)").arg(platform);
    const auto session = qEnvironmentVariable("XDG_SESSION_TYPE");
    auto desktopSession = tr("Unknown");
    if (session == QStringLiteral("x11"))
      desktopSession = tr("X11");
    else if (session == QStringLiteral("wayland"))
      desktopSession = tr("Wayland");
    QStringList lines{
        QStringLiteral("BeebEmMint %1").arg(QStringLiteral(BEEBEMMINT_VERSION)),
        tr("Runtime: %1").arg(qEnvironmentVariableIsSet("APPIMAGE") ? tr("AppImage") : tr("Native executable")),
        tr("OS: %1 (%2)").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture()),
        tr("Display backend: %1").arg(displayBackend),
        tr("Desktop session: %1").arg(desktopSession),
        tr("Qt: %1").arg(QString::fromLatin1(qVersion())),
        tr("SDL: %1.%2.%3").arg(SDL_VERSIONNUM_MAJOR(sdlVersion))
            .arg(SDL_VERSIONNUM_MINOR(sdlVersion)).arg(SDL_VERSIONNUM_MICRO(sdlVersion)),
        tr("SDL audio: %1 (sound %2)").arg(audioDriver ? QString::fromLatin1(audioDriver) : tr("Unavailable"),
                                          SoundEnabled ? tr("On") : tr("Off")),
    };
    lines.append(HardwareSummary());
    QApplication::clipboard()->setText(lines.join(QLatin1Char('\n')));
    statusBar()->showMessage(tr("Diagnostics copied to the clipboard."), 4000);
  }

  // Choose a floppy image or ZIP member and optionally boot it.
  void ChooseDisc(int drive, bool boot = false) {
    QFileDialog dialog(this,
                       boot ? tr("Run Disc") : tr("Load Disc %1").arg(drive));
    QCheckBox *bootAfterInsert = nullptr;
    if (drive == 0 && !boot) {
      dialog.setOption(QFileDialog::DontUseNativeDialog);
      bootAfterInsert =
          new QCheckBox(tr("Boot disc after inserting (Shift+Break)"), &dialog);
      dialog.layout()->addWidget(bootAfterInsert);
    }
    dialog.setFileMode(QFileDialog::ExistingFile);
    if (!discFolder.isEmpty() && QDir(discFolder).exists())
      dialog.setDirectory(discFolder);
    dialog.setNameFilter(tr(
        "Disc images and ZIP archives (*.ssd *.dsd *.fsd *.adf *.adl *.img *.zip "
        "*.SSD *.DSD *.FSD *.ADF *.ADL *.IMG *.ZIP);;All files (*)"));
    if (dialog.exec() == QDialog::Accepted &&
        !dialog.selectedFiles().isEmpty()) {
      const auto path = dialog.selectedFiles().front();
      const bool shouldBoot =
          boot || (bootAfterInsert && bootAfterInsert->isChecked());
      QString error;
      OpenDiscSource(path, drive, shouldBoot, error);
      if (!error.isEmpty())
        QMessageBox::warning(this, tr("Could not load disc"), error);
    }
    screen->setFocus();
  }

  // Reload active ROM assignments using the reset preference shared by both entry points.
  void ReloadActiveRoms() {
    if (hardResetOnRomChange) {
      ResetMachine(false, true);
    } else {
      BeebReadRoms();
      RefreshWritableRomActions();
    }
  }

  // Assign a dropped ROM to a sideways bank for the current machine model.
  int AssignDroppedRom(const QString &path, QString &error) {
    const auto absolute = QFile::encodeName(QFileInfo(path).absoluteFilePath());
    const QDir romFolder(QFile::decodeName(host.userPath.c_str()) + "/BeebFile");
    const auto filename = absolute.toStdString();
    if (absolute.endsWith(ROM_WRITABLE) || absolute.contains(char(10)) ||
        absolute.contains(char(13)) || !IsReadableRom(romFolder, filename, false)) {
      error = tr("Could not load sideways ROM %1.").arg(QFileInfo(path).fileName());
      return -1;
    }

    QStringList bankChoices;
    int preferred = ROM_BANK_COUNT - 1;
    bool foundEmpty = false;
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
      const auto &existing = RomConfig.GetFileName(MachineType, ROM_BANK_COUNT - bank);
      const auto label = existing == BANK_EMPTY ? tr("Empty")
                       : existing == BANK_RAM ? tr("RAM")
                       : QFileInfo(StartupRomPath(romFolder, existing)).fileName();
      bankChoices.append(tr("Slot %1 — %2").arg(bank).arg(label));
      if (existing == BANK_EMPTY && !foundEmpty) {
        preferred = bank;
        foundEmpty = true;
      }
    }
    bool confirmed = false;
    const auto choice = QInputDialog::getItem(
        this, tr("Load ROM"), tr("Choose a slot for %1").arg(QFileInfo(path).fileName()),
        bankChoices, preferred, false, &confirmed);
    if (!confirmed) return -1;
    const int bank = bankChoices.indexOf(choice);
    if (bank < 0) return -1;
    const int row = ROM_BANK_COUNT - bank;
    if (RomConfig.GetFileName(MachineType, row) == filename)
      return bank;
    if (hardResetOnRomChange &&
        QMessageBox::question(this, tr("Reset BBC"),
                              tr("Apply the ROM change and reset the BBC? "
                                 "This clears its RAM.")) != QMessageBox::Yes)
      return -1;
    RomConfig.SetFileName(MachineType, row, filename);
    ReloadActiveRoms();
    return bank;
  }

  // Edit per-model ROM assignments and apply the requested reset policy.
  void ShowRomConfiguration() {
    RomConfigFile draft = RomConfig;
    const QDir romFolder(QFile::decodeName(host.userPath.c_str()) +
                         "/BeebFile");
    QDialog dialog(this);
    dialog.setWindowTitle(tr("BeebEm ROM Configuration"));
    dialog.resize(665, 530);
    auto *layout = new QVBoxLayout(&dialog);
    auto *modelRow = new QHBoxLayout;
    auto *modelLabel = new QLabel(tr("&Model:"), &dialog);
    auto *models = new QComboBox(&dialog);
    modelLabel->setBuddy(models);
    for (int i = 0; i < MODEL_COUNT; ++i)
      models->addItem(QString::fromLatin1(GetModelName(static_cast<Model>(i))));
    models->setCurrentIndex(static_cast<int>(MachineType));
    modelRow->addWidget(modelLabel);
    modelRow->addWidget(models);
    modelRow->addStretch();
    layout->addLayout(modelRow);

    const auto startupKey =
        StartupRomKey(QFile::decodeName(host.userPath.c_str()));
    QSettings settings("BeebEmMint", "BeebEmMint");
    const bool hadStartupProfile = settings.contains(startupKey);
    auto *startupProfile =
        new QCheckBox(tr("Use this configuration on startup"), &dialog);
    startupProfile->setChecked(hadStartupProfile);
    layout->addWidget(startupProfile);

    auto *body = new QHBoxLayout;
    layout->addLayout(body, 1);
    auto *table = new QTableWidget(ROM_BANK_COUNT + 1, 2, &dialog);
    table->setHorizontalHeaderLabels({tr("Bank"), tr("ROM File")});
    table->horizontalHeader()->setSectionResizeMode(
        0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->verticalHeader()->setDefaultSectionSize(
        table->fontMetrics().height() + 4);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    body->addWidget(table, 1);

    auto *commands = new QVBoxLayout;
    body->addLayout(commands);
    auto addButton = [&](const QString &label) {
      auto *button = new QPushButton(label, &dialog);
      button->setAutoDefault(false);
      commands->addWidget(button);
      return button;
    };
    auto *select = addButton(tr("Select ROM"));
    auto *writable = addButton(tr("Mark Writable"));
    auto *ram = addButton(tr("RAM"));
    auto *empty = addButton(tr("Empty"));
    commands->addSpacing(12);
    auto *move = new QHBoxLayout;
    auto *up = new QPushButton(tr("Up"), &dialog);
    auto *down = new QPushButton(tr("Down"), &dialog);
    up->setAutoDefault(false);
    down->setAutoDefault(false);
    move->addWidget(up);
    move->addWidget(down);
    commands->addLayout(move);
    commands->addSpacing(12);
    auto *load = addButton(tr("Load Config"));
    auto *save = addButton(tr("Save Config"));
    auto *defaults = addButton(tr("Bundled Defaults"));
    commands->addStretch();
    auto *ok = addButton(tr("OK"));
    ok->setDefault(true);
    auto *cancel = addButton(tr("Cancel"));
    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);

    auto model = [&] { return static_cast<Model>(models->currentIndex()); };
    auto refreshButtons = [&] {
      const int row = table->currentRow();
      const bool sideways = row > 0;
      select->setEnabled(row >= 0);
      ram->setEnabled(sideways);
      empty->setEnabled(sideways);
      up->setEnabled(row > 1);
      down->setEnabled(sideways && row < ROM_BANK_COUNT);
      writable->setEnabled(sideways &&
                           draft.GetFileName(model(), row) != BANK_EMPTY &&
                           draft.GetFileName(model(), row) != BANK_RAM);
    };
    auto refresh = [&] {
      for (int row = 0; row <= ROM_BANK_COUNT; ++row) {
        if (!table->item(row, 0)) {
          table->setItem(
              row, 0,
              new QTableWidgetItem(
                  row == 0 ? tr("OS")
                           : QStringLiteral("%1").arg(ROM_BANK_COUNT - row, 2,
                                                      10, QLatin1Char('0'))));
          table->setItem(row, 1, new QTableWidgetItem);
        }
        table->item(row, 1)->setText(
            QFile::decodeName(draft.GetFileName(model(), row).c_str()));
      }
      refreshButtons();
    };
    refresh();
    table->setCurrentCell(0, 0);
    refreshButtons();
    connect(table, &QTableWidget::currentCellChanged, &dialog, refreshButtons);
    connect(models, &QComboBox::currentIndexChanged, &dialog, refresh);

    auto setBank = [&](const std::string &value) {
      const int row = table->currentRow();
      if (row < 0)
        return;
      draft.SetFileName(model(), row, value);
      refresh();
      table->setFocus();
    };
    connect(select, &QPushButton::clicked, &dialog, [&] {
      const int row = table->currentRow();
      const auto path = QFileDialog::getOpenFileName(
          &dialog, tr("Select ROM"), romFolder.absolutePath(),
          tr("ROM images (*.rom *.ROM *.bin *.BIN);;All files (*)"));
      if (path.isEmpty())
        return;
      const auto name = QFile::encodeName(path);
      if (name.endsWith(ROM_WRITABLE) ||
          !IsReadableRom(romFolder, name.toStdString(), row == 0)) {
        QMessageBox::warning(&dialog, tr("ROM Configuration"),
                             tr("The ROM is unreadable or has an unsupported "
                                "size or filename."));
        return;
      }
      setBank(name.toStdString());
    });
    connect(writable, &QPushButton::clicked, &dialog, [&] {
      QByteArray name(draft.GetFileName(model(), table->currentRow()).c_str());
      if (name.endsWith(ROM_WRITABLE))
        name.chop(QByteArray(ROM_WRITABLE).size());
      else
        name += ROM_WRITABLE;
      setBank(name.toStdString());
    });
    connect(ram, &QPushButton::clicked, &dialog, [&] { setBank(BANK_RAM); });
    connect(empty, &QPushButton::clicked, &dialog,
            [&] { setBank(BANK_EMPTY); });
    auto moveBank = [&](int offset) {
      const int row = table->currentRow();
      draft.Swap(model(), row, row + offset);
      refresh();
      table->setCurrentCell(row + offset, 0);
      table->setFocus();
    };
    connect(up, &QPushButton::clicked, &dialog, [&] { moveBank(-1); });
    connect(down, &QPushButton::clicked, &dialog, [&] { moveBank(1); });
    connect(load, &QPushButton::clicked, &dialog, [&] {
      const auto path = QFileDialog::getOpenFileName(
          &dialog, tr("Load ROM Configuration"), romFolder.absolutePath(),
          tr("ROM configuration (*.cfg *.CFG);;All files (*)"));
      if (path.isEmpty())
        return;
      QFile file(path);
      constexpr qint64 maxConfigSize = 1024 * 1024;
      if (file.open(QIODevice::ReadOnly) && file.size() <= maxConfigSize) {
        const auto bytes = file.read(maxConfigSize + 1);
        if (file.error() == QFileDevice::NoError &&
            ReadRomConfiguration(bytes, draft)) {
          refresh();
          return;
        }
      }
      QMessageBox::warning(&dialog, tr("ROM Configuration"),
                           tr("Could not load this ROM configuration."));
    });
    connect(save, &QPushButton::clicked, &dialog, [&] {
      QFileDialog chooser(&dialog, tr("Save ROM Configuration"),
                          romFolder.absolutePath(),
                          tr("ROM configuration (*.cfg)"));
      chooser.setAcceptMode(QFileDialog::AcceptSave);
      chooser.setDefaultSuffix("cfg");
      if (chooser.exec() != QDialog::Accepted)
        return;
      std::ostringstream output;
      QSaveFile file(chooser.selectedFiles().front());
      if (draft.Write(output) && file.open(QIODevice::WriteOnly)) {
        const auto bytes = QByteArray::fromStdString(output.str());
        if (file.write(bytes) == bytes.size() && file.commit())
          return;
      }
      QMessageBox::warning(&dialog, tr("ROM Configuration"),
                           tr("Could not save the ROM configuration."));
    });
    connect(defaults, &QPushButton::clicked, &dialog, [&] {
      draft = DefaultMachineRomConfig();
      refresh();
    });
    bool activeRomsChanged = false;
    connect(ok, &QPushButton::clicked, &dialog, [&] {
      activeRomsChanged = false;
      for (int row = 0; row <= ROM_BANK_COUNT; ++row)
        activeRomsChanged |= draft.GetFileName(MachineType, row) !=
                             RomConfig.GetFileName(MachineType, row);
      if (activeRomsChanged || startupProfile->isChecked()) {
        const int badRow = FirstInvalidModelRom(draft, MachineType, romFolder);
        if (badRow >= 0) {
          QMessageBox::warning(
              &dialog, tr("ROM Configuration"),
              tr("Could not load ROM %1 for the running model.")
                  .arg(QFile::decodeName(
                      draft.GetFileName(MachineType, badRow).c_str())));
          return;
        }
      }
      if (activeRomsChanged && hardResetOnRomChange &&
          QMessageBox::question(&dialog, tr("Reset BBC"),
                                tr("Apply the ROM changes and reset the BBC? "
                                   "This clears its RAM.")) != QMessageBox::Yes)
        return;
      if (startupProfile->isChecked()) {
        auto savedDraft = draft;
        for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
          const int row = ROM_BANK_COUNT - bank;
          if (!launchBankFiles[bank].empty() &&
              draft.GetFileName(launchRomModel, row) == launchBankFiles[bank]) {
            savedDraft.SetFileName(
                launchRomModel, row,
                launchRomBase.GetFileName(launchRomModel, row));
          }
        }
        std::ostringstream output;
        if (!savedDraft.Write(output)) {
          QMessageBox::warning(
              &dialog, tr("ROM Configuration"),
              tr("Could not encode the startup ROM configuration."));
          return;
        }
        settings.setValue(startupKey, QByteArray::fromStdString(output.str()));
      } else if (hadStartupProfile) {
        settings.remove(startupKey);
      }
      if (startupProfile->isChecked() || hadStartupProfile) {
        settings.sync();
        if (settings.status() != QSettings::NoError) {
          QMessageBox::warning(
              &dialog, tr("ROM Configuration"),
              tr("Could not save the startup ROM preference."));
          return;
        }
      }
      dialog.accept();
    });
    if (dialog.exec() == QDialog::Accepted) {
      RomConfig = std::move(draft);
      if (activeRomsChanged)
        ReloadActiveRoms();
    }
    screen->setFocus();
  }

  // Show the media details appropriate to the guest's active filing system.
  void UpdateMediaStatus() {
    const auto media = ActiveMediaStatus();
    const bool drives = media == MediaStatus::Drives;
    for (auto *label : labels)
      label->setVisible(drives);
    activeMediaLabel->setVisible(!drives);
    if (drives)
      return;

    QString text, path;
    if (media == MediaStatus::Tape) {
      if (SerialGetTapeState() == SerialTapeState::NoTape) {
        text = tr("Tape: Empty");
      } else {
        path = QFile::decodeName(TapeFileName);
        text = tr("Tape: %1")
                   .arg(path.isEmpty() ? tr("(Untitled)")
                                       : QFileInfo(path).fileName());
      }
    } else {
      text = tr("ROM filing system");
    }
    activeMediaLabel->setText(text);
    activeMediaLabel->setToolTip(path);
  }

  // Release a ZIP image's temporary directory after the drive changes or ejects.
  void UpdateDrive(int drive) {
    const auto &info = DiscInfo[drive];
    const auto path = QFile::decodeName(info.FileName);
    if (zipDiscs[drive] &&
        (!info.Loaded || !path.startsWith(zipDiscs[drive]->path() + '/')))
      zipDiscs[drive].reset();
    const bool hasFloppy = MachineType != Model::MasterET;
    if (auto *load = findChild<QAction *>(drive == 0 ? "IDM_LOADDISC0"
                                                     : "IDM_LOADDISC1"))
      load->setEnabled(hasFloppy);
    if (auto *create =
            findChild<QAction *>(drive == 0 ? "IDM_NEWDISC0" : "IDM_NEWDISC1"))
      create->setEnabled(hasFloppy);
    if (auto *run = findChild<QAction *>("IDM_RUNDISC"))
      run->setEnabled(hasFloppy);
    eject[drive]->setEnabled(info.Loaded);
    const bool writable = IsMountedDiscWritable(drive);
    const QSignalBlocker blocker(protect[drive]);
    protect[drive]->setEnabled(info.Loaded && info.Type != DiscType::FSD &&
                               !IsZipMediaPath(path));
    protect[drive]->setChecked(!writable);
    const auto name = QFileInfo(path).fileName();
    labels[drive]->setText(
        info.Loaded
            ? (writable ? tr("Drive %1: %2").arg(drive).arg(name)
                        : tr("Drive %1: %2 (read-only)").arg(drive).arg(name))
            : tr("Drive %1: Empty").arg(drive));
    labels[drive]->setToolTip(path);
    for (int slot = drive; slot < 4; slot += 2) {
      const bool available = HasDFSDisc(slot);
      importFiles[slot]->setEnabled(available && writable);
      exportFiles[slot]->setEnabled(available);
    }
  }

  BeebWin &host;
  QtKeyboard keyboard;
  Model launchRomModel;
  RomConfigFile launchRomBase;
  std::array<std::string, ROM_BANK_COUNT> launchBankFiles;
  MintTitleBar *titleBar = nullptr;
  QMenuBar *commandBar = nullptr;
  QLabel *hardwareIndicator = nullptr;
  QMenu *recentMediaMenu = nullptr;
  QVariantList recentMedia;
  QAction *speechAction = nullptr;
  QAction *music5000Action = nullptr;
  std::array<QAction *, 3> jimRamActions{};
  std::optional<JimRam::Card> jimRamLaunchPreference;
  bool speechRequested = false;
  QAction *scsiAction = nullptr;
  QAction *ideAction = nullptr;
  QString hardDriveFolder;
  QProcess *hardDriveImport = nullptr;
  HardDrive hardDriveRequested = HardDrive::None;
  QtTape tape;
  QByteArray pasteBytes;
  qsizetype pasteOffset = 0;
  unsigned bootScriptStartFrame = 0;
  bool bootScriptWaiting = false;
  static constexpr qint64 NoJoystick = 0;
  static constexpr qint64 AnalogueMouse = -1;
  static constexpr qint64 DigitalMouse = -2;
  struct CloseJoystick {
    // Close the SDL joystick owned by this handle.
    void operator()(SDL_Joystick *joystick) const {
      SDL_CloseJoystick(joystick);
    }
  };
  using JoystickHandle = std::unique_ptr<SDL_Joystick, CloseJoystick>;
  std::array<JoystickHandle, 2> joysticks{};
  std::array<qint64, 2> joystickSources{};
  std::array<int, 2> joystickFireButtons{-1, -1};
  std::array<QKeySequence, 8> breakoutBindings{};
  std::array<int, 8> breakoutHeldKeys{};
  unsigned breakoutWasHigh = 0;
  std::unique_ptr<QDialog> breakoutDialog;
  std::array<QAction *, ROM_BANK_COUNT> writableRomActions{};
  QTimer printerTimer;
  QByteArray printerBuffer;
  QString printerPath;
  bool printerClipboardDirty = false;
  bool printerUseFile = false;
  QString serialPath;
  bool serialHardwareFlow = false;
  QAction *serialSwitch = nullptr;
  QAction *serialDestination = nullptr;
  QAction *printerSwitch = nullptr;
  QAction *printerFile = nullptr;
  QAction *printerClipboard = nullptr;
  QAction *printerTranslate = nullptr;
  QElapsedTimer timing;
  QElapsedTimer rateClock;
  qint64 deadline = 0;
  qint64 lastPresentation = 0;
  DiscBootDisplay bootDisplay;
  std::vector<std::string> bootBannerText;
  qint64 bootSkipDeadline = 0;
  bool previousStrykerCyanSky = false;
  qint64 measuredCycles = 0;
  int presentedFrames = 0;
  int fpsLimit = 0;
  double speed = 1.0;
  bool paused = false;
  bool hardResetOnRomChange = true;
  QAction *pauseAction = nullptr;
  QAction *debuggerAction = nullptr;
  QAction *econetAction = nullptr;
  bool econetRequested = false;
  int econetStationOverride = 0;
  bool showEconetStation = false;
  QAction *tubeNone = nullptr;
  QAction *tube65C02 = nullptr;
  QAction *tubeAcornZ80 = nullptr;
  QAction *tubeTorchZ80 = nullptr;
  QAction *tubeMaster512 = nullptr;
  QAction *tubeAcornArm = nullptr;
  QAction *tubeSprowArm = nullptr;
  std::array<QAction *, MODEL_COUNT> modelActions{};
  std::unique_ptr<QDialog> debuggerDialog;
  QPlainTextEdit *debuggerConsole = nullptr;
  QListWidget *debuggerBreakpointList = nullptr;
  QListWidget *debuggerWatchList = nullptr;
  QCheckBox *debuggerHost = nullptr;
  QCheckBox *debuggerParasite = nullptr;
  QCheckBox *debuggerRom = nullptr;
  QCheckBox *debuggerOs = nullptr;
  QCheckBox *debuggerBreakpointsEnabled = nullptr;
  QCheckBox *debuggerBreakOnBrk = nullptr;
  QCheckBox *debuggerBigEndian = nullptr;
  QCheckBox *debuggerDecimal = nullptr;
  std::array<QCheckBox *, static_cast<unsigned>(DebugType::Last)>
      debuggerTrace{};
  std::array<QCheckBox *, static_cast<unsigned>(DebugType::Last)>
      debuggerTraceBreak{};
  std::map<std::pair<uint32_t, uint32_t>, QString> debuggerBreakpoints;
  std::map<std::pair<uint32_t, uint32_t>, QString> parasiteBreakpoints;
  std::map<std::pair<uint32_t, uint32_t>, QString> z80Breakpoints;
  std::map<std::pair<uint32_t, uint32_t>, QString> armBreakpoints;
  std::map<std::pair<uint32_t, uint32_t>, QString> sprowBreakpoints;
  bool parasiteBreakpointHit = false;
  int64_t skipParasiteAddress = -1;
  std::map<int, std::pair<int, QString>> debuggerWatches;
  bool debuggerDeviceBreak = false;
  int stepOverAddress = -1;
  unsigned char stepOverStack = 0;
  bool pausedAtBreakpoint = false;
  bool skipBreakpointOnce = false;
  bool freezeInactive = false;
  bool fullscreenAspect = true;
  bool showRate = true;
  QString titleRate;
  QAction *hostSpeechAction = nullptr;
  QAction *hostSpeechAutoAction = nullptr;
  QAction *hostSpeechPunctuationAction = nullptr;
  QProcess hostSpeechProcess;
  QString hostSpeechProgram;
  QStringList hostSpeechQueue;
  QByteArray hostSpeechInput;
  ScreenSpeechText speechText;
  int hostSpeechRate = 175;
  QProcess videoEncoder;
  QTimer videoEndTimeout;
  std::unique_ptr<QTemporaryFile> videoOutput;
  std::unique_ptr<QTemporaryFile> videoAudio;
  std::unique_ptr<QTemporaryFile> videoMuxOutput;
  QString videoEncoderPath;
  unsigned videoAudioRate = 0;
  bool videoAudioUnavailable = false;
  QAction *videoStart = nullptr;
  QAction *videoEnd = nullptr;
  QActionGroup *videoResolutions = nullptr;
  QActionGroup *videoSkips = nullptr;
  QString videoDestination;
  QString videoFailure;
  QByteArray videoEncoderError;
  QSize configuredVideoSize;
  QSize videoSize;
  int videoFrameSkip = 0;
  unsigned videoSeenFrames = 0;
  unsigned videoWrittenFrames = 0;
  bool videoFinalizing = false;
  bool videoTruncated = false;
  bool closeAfterVideo = false;
  QSize captureSize;
  QByteArray captureFormat = "png";
  Display *screen = nullptr;
  std::array<std::unique_ptr<QTemporaryDir>, 2> zipDiscs;
  bool protectOnLoad = true;
  bool preferencesEnabled = true;
  bool amxPreference = false;
  int amxMapWidth = 320;
  int amxPercent = 30;
  static constexpr int masterCmosSize = 50;
  QAction *autosaveCmos = nullptr;
  QAction *autosavePreferences = nullptr;
  QAction *rememberFolders = nullptr;
  QString discFolder;
  QString stateFolder;
  QAction *dragCopyAction = nullptr;
  QAction *dragCopyConfirmAction = nullptr;
  QAction *rightClickPasteAction = nullptr;
  QAction *rightClickConfirmAction = nullptr;
  std::vector<std::pair<QString, QAction *>> savedOptions;
  std::vector<std::pair<QString, QActionGroup *>> savedChoices;
  std::array<QAction *, 2> eject{};
  std::array<QAction *, 2> protect{};
  std::array<QAction *, 4> importFiles{};
  std::array<QAction *, 4> exportFiles{};
  std::array<QLabel *, 2> labels{};
  QLabel *activeMediaLabel = nullptr;
};

// Run the frontend smoke checks and verify Model B boots and accepts keyboard input.
bool SmokeTest(Window &window, BeebWin &host) {
  QTemporaryDir dir;
  if (!dir.isValid())
    return false;
  const auto good = dir.filePath(QStringLiteral("test.ssd"));
  const auto bad = dir.filePath(QStringLiteral("broken.fsd"));
  auto write = [](const QString &path, const QByteArray &data) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() &&
           file.flush();
  };
  if (!write(good, QByteArray(512, '\0')) || !write(bad, QByteArray("bad")) ||
      !window.TestMenus(good, bad))
    return false;

  for (int stage = 0; stage < 3; ++stage) {
    const unsigned until = (stage == 0) ? 250 : (stage == 1 ? 254 : 262);
    while (host.frames < until && !host.failed)
      RunMachineBatch(host);
    if (host.failed)
      return false;
    if (stage < 2)
      window.TestKey(stage == 0);
  }
  window.TestKey(true, true);
  while (host.frames < 266 && !host.failed)
    RunMachineBatch(host);
  window.TestKey(false, true);
  QApplication::processEvents();
  if (!CheckBoot(host))
    return false;
  for (int line = 0; line < CRTC_VerticalDisplayed; ++line) {
    char text[256];
    VideoGetText(text, line);
    if (std::string_view(text).find(">A*") != std::string_view::npos)
      return window.TestStates(dir.path(), good) &&
             window.TestTape(dir.path()) && window.TestDiscs(dir.path());
  }
  SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
               "Logical keyboard did not produce an asterisk");
  return false;
}

struct SDLSession {
  // Release SDL resources when the frontend exits.
  ~SDLSession() {
    TraceShutdown("closing SDL");
    SDL_Quit();
    TraceShutdown("SDL closed");
  }
};

// Prefer X11 with a Wayland fallback while respecting explicit Qt platform choices.
void SelectPlatform(int argc, char **argv) {
  if (qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
    return;
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument(argv[i]);
    if (argument == "-platform" || argument.rfind("-platform=", 0) == 0)
      return;
  }
  qputenv("QT_QPA_PLATFORM", QByteArray("xcb;wayland"));
}
} // namespace

// Write the embedded command-line help to the requested stream.
void PrintUsage(FILE *output) { std::fputs(CommandLineHelp(), output); }

// Dispatch internal commands or initialise the Qt frontend and start the machine.
int main(int argc, char **argv) {
  // Handle internal ZIP requests before starting Qt's graphical application.
  if (argc > 1 && std::string_view(argv[1]) == ZipWorkerOption)
    return RunZipWorker(argc - 2, argv + 2);
  if (argc == 2 && (std::string_view(argv[1]) == "--help" ||
                    std::string_view(argv[1]) == "-h")) {
    PrintUsage(stdout);
    return 0;
  }
  const bool configWasFirst =
      argc > 1 && std::string_view(argv[1]) == "--autoconfig";
  SelectPlatform(argc, argv);
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QApplication app(argc, argv);
  MintDialogTheme dialogTheme;
  app.installEventFilter(&dialogTheme);
  QApplication::setDesktopFileName(QStringLiteral("BeebEmMint"));
  QApplication::setWindowIcon(QIcon(
      QDir(RuntimeDataDirectory()).filePath(QStringLiteral("BeebEmMint.png"))));
  LaunchOptions options;
  const auto optionError =
      !configWasFirst && argc > 1 && std::string_view(argv[1]) == "--autoconfig"
          ? std::string("--autoconfig must be the first argument.")
          : ParseLaunchOptions(argc, argv, options);
  if (!optionError.empty()) {
    std::fprintf(stderr, "%s\n", optionError.c_str());
    PrintUsage(stderr);
    return 2;
  }
  if (options.help) {
    PrintUsage(stdout);
    return 0;
  }
  const bool smoke = options.smoke;

  SDLSession sdl;
  auto host = std::make_unique<BeebWin>();
  const auto runtimeData = RuntimeDataDirectory();
  const auto data = QFile::encodeName(runtimeData);
  const QDir bundledData(BundledUserData());
  auto activeUserData = bundledData.absolutePath();
  if (!smoke) {
    const QSettings settings("BeebEmMint", "BeebEmMint");
    activeUserData = settings.value("folders/userData").toString();
    if (!activeUserData.isEmpty()) {
      const auto selected = QDir(activeUserData).canonicalPath();
      const auto bundled = bundledData.canonicalPath();
      if (!bundled.isEmpty() &&
          (selected == bundled || selected.startsWith(bundled + QLatin1Char('/'))))
        activeUserData.clear();
    }
    if (activeUserData.isEmpty())
      activeUserData = QDir::home().filePath(QStringLiteral("BeebEmMint"));
    const QDir destination(activeUserData);
    const auto error = !QDir().mkpath(destination.absolutePath())
        ? QObject::tr("Could not create %1.").arg(destination.absolutePath())
        : SeedUserData(bundledData, destination);
    if (!error.isEmpty()) {
      QMessageBox::critical(nullptr, QObject::tr("User Data Folder"), error);
      return 1;
    }
    activeUserData = destination.absolutePath();
  }
  const auto userData = QFile::encodeName(activeUserData);
  const auto romFolder = QDir(activeUserData + "/BeebFile");
  std::array<std::string, ROM_BANK_COUNT> overrides;
  for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
    const auto &choice = options.banks[bank];
    if (choice.ram) {
      overrides[bank] = BANK_RAM;
    } else if (!choice.rom.empty()) {
      const auto supplied =
          QFile::decodeName(QByteArray(choice.rom.data(), choice.rom.size()));
      const auto absolute =
          QFile::encodeName(QDir::current().absoluteFilePath(supplied));
      overrides[bank] = absolute.toStdString();
      if (absolute.endsWith(ROM_WRITABLE) || absolute.contains('\n') ||
          absolute.contains('\r') ||
          !IsReadableRom(romFolder, overrides[bank], false)) {
        std::fprintf(stderr, "Cannot load --rom in bank %d: %s\n", bank,
                     absolute.constData());
        return 1;
      }
    }
  }
  const auto withOverrides = [&](RomConfigFile config) {
    for (int bank = 0; bank < ROM_BANK_COUNT; ++bank) {
      if (!overrides[bank].empty())
        config.SetFileName(options.model, ROM_BANK_COUNT - bank,
                           overrides[bank]);
    }
    return config;
  };

  auto baseRoms = DefaultMachineRomConfig();
  if (!smoke) {
    const QSettings settings("BeebEmMint", "BeebEmMint");
    const auto key = StartupRomKey(activeUserData);
    if (settings.contains(key)) {
      RomConfigFile savedRoms;
      if (ReadRomConfiguration(settings.value(key).toByteArray(), savedRoms) &&
          FirstInvalidModelRom(withOverrides(savedRoms), options.model,
                               romFolder) < 0) {
        baseRoms = savedRoms;
      } else {
        QMessageBox::warning(
            nullptr, QObject::tr("ROM Configuration"),
            QObject::tr("The saved startup ROM configuration is invalid or a "
                        "ROM file is missing. "
                        "Starting with the default configuration."));
      }
    }
  }
  const auto checkedRoms = withOverrides(baseRoms);
  for (;;) {
    QStringList missingRoms;
    for (int row = 0; row <= ROM_BANK_COUNT; ++row) {
      const auto &name = checkedRoms.GetFileName(options.model, row);
      if (row && (name == BANK_EMPTY || name == BANK_RAM))
        continue;
      if (!IsReadableRom(romFolder, name, row == 0))
        missingRoms.append(StartupRomPath(romFolder, name));
    }
    missingRoms.removeDuplicates();
    QString instructions;
    if (!missingRoms.isEmpty()) {
      instructions = QObject::tr(
          "BeebEmMint needs the following ROM files to start as %1. "
          "Import an unpacked BeebEm folder or copy readable ROM images "
          "to these exact paths. The OS ROM must be 16 KiB.\n\n%2")
          .arg(QString::fromLatin1(GetModelName(options.model)),
               missingRoms.join(QLatin1Char('\n')));
    } else {
      instructions = LoadTubeRom(options.tube, std::filesystem::path(userData.constData()));
      if (instructions.isEmpty())
        break;
    }
    std::fprintf(stderr, "%s\n", qPrintable(instructions));
    if (smoke)
      return 1;
    const auto downloadLink = QStringLiteral("<a href=\"http://www.mkw.me.uk/beebem/\">%1</a>")
                                  .arg(QObject::tr("HERE").toHtmlEscaped());
    const auto download = QObject::tr("The BeebEm .zip file can be downloaded from %1.")
                              .toHtmlEscaped().arg(downloadLink);
    const auto details = instructions.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    QMessageBox message(QMessageBox::Warning, QObject::tr("ROM Files Needed"),
                        details + QStringLiteral("<p>") + download + QStringLiteral("</p>"),
                        QMessageBox::Close);
    message.setTextFormat(Qt::RichText);
    message.setTextInteractionFlags(Qt::TextBrowserInteraction | Qt::TextSelectableByKeyboard);
    for (auto *label : message.findChildren<QLabel *>())
      label->setOpenExternalLinks(true);
    auto *import = message.addButton(QObject::tr("Import BeebEm Folder…"), QMessageBox::ActionRole);
    message.exec();
    if (message.clickedButton() != import)
      return 1;
    ImportBeebEmData(nullptr, QDir(activeUserData));
  }

  const auto keyboardDirectory = QDir(activeUserData).filePath(QStringLiteral("Keyboard"));
  if (!QtKeyboard::CanLoadDefaultMaps(keyboardDirectory)) {
    const auto error = QObject::tr(
        "BeebEmMint could not read its default keyboard maps in %1. "
        "Check that Default.kmap, USLogical.kmap and DefaultUser.kmap are present and valid.")
        .arg(keyboardDirectory);
    std::fprintf(stderr, "%s\n", qPrintable(error));
    if (!smoke)
      QMessageBox::critical(nullptr, QObject::tr("Keyboard Maps Needed"), error);
    return 1;
  }

  MachineType = options.model;
  TubeType = options.tube;
  if (!BootMachine(*host, std::filesystem::path(data.constData()),
                   std::filesystem::path(userData.constData()), &checkedRoms))
    return 1;
  MachineAudio audio;
  Window window(*host, options, baseRoms);
  if (options.jimRam != JimRam::Card::None) {
    const auto error = window.EnableLaunchJimRam(options.jimRam);
    if (!error.isEmpty()) {
      std::fprintf(stderr, "JIM RAM: %s\n", qPrintable(error));
      return 1;
    }
  }
  if (!window.ApplyLaunchHardware(options)) {
    std::fputs("Could not enable Econet. Check Econet.cfg and the station's "
               "UDP port.\n",
               stderr);
    return 1;
  }
  const auto openLaunchMedia = [&](const std::string &path, int drive,
                                   bool boot, bool discOnly) {
    if (path.empty())
      return true;
    const auto filename = QFile::decodeName(path.c_str());
    if (discOnly && MediaTypeForPath(filename) != MediaType::Disc) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s requires a disc image.",
                   drive == 1 ? "--drive1" : boot ? "--run" : "--drive0");
      return false;
    }
    QString error;
    if (window.OpenMedia(filename, drive, boot, error))
      return true;
    if (!error.isEmpty())
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s", qPrintable(error));
    return false;
  };
  if (!smoke && (!openLaunchMedia(options.media, 0, options.boot, options.discOnly) ||
                 !openLaunchMedia(options.drive1Media, 1, false, true)))
    return 1;
  if (options.bootSkip)
    window.StartBootSkip();
  if (!options.script.empty()) {
    const auto error =
        window.QueueBootScript(QFile::decodeName(options.script.c_str()));
    if (!error.isEmpty()) {
      std::fprintf(stderr, "%s\n", qPrintable(error));
      return 1;
    }
  }
  SDL_Log("BeebEmMint Qt using %s", qPrintable(QApplication::platformName()));
  window.show();
  QTimer timer;
  if (smoke) {
    if (!SmokeTest(window, *host))
      return 1;
    // Require the main window to exit explicitly, even if another window is
    // open.
    app.setQuitOnLastWindowClosed(false);
    QTimer::singleShot(0, &window, [&window] {
      if (!window.close())
        QCoreApplication::exit(1);
    });
    QTimer::singleShot(2000, &app, [] { QCoreApplication::exit(1); });
  } else {
    timer.setTimerType(Qt::PreciseTimer);
    QObject::connect(&timer, &QTimer::timeout, &window, &Window::Tick);
    timer.start(1);
  }
  const int result = app.exec();
  timer.stop();
  TraceShutdown(result == 0 ? "event loop returned 0"
                            : "event loop returned an error");
  SerialEjectTape();
  if (NativeFDC) {
    FreeDiscImage(0);
    FreeDiscImage(1);
  } else {
    Close1770Disc(0);
    Close1770Disc(1);
  }
  TraceShutdown("floppy and tape images closed");
  return result;
}
