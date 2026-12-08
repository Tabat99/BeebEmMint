// SPDX-License-Identifier: GPL-2.0-or-later
// Connects emulated serial I/O to Linux serial devices or TCP streams and handles optional
// IP232 framing.

#include "PosixSerial.h"

#include <cerrno>
#include <chrono>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <termios.h>
#include <unistd.h>

namespace {
int fd = -1;
bool tcpSerial = false;
struct Ip232State {
    bool enabled = false;
    bool receivedEscape = false;
    bool peerReady = true;
    bool dataSuffixPending = false;
    int queuedRts = -1;
    int rtsSuffix = -1;
} ip232State;
termios original{};
std::string error;

// Save the host system error along with the operation that failed.
void SetError(const char* operation)
{
    const int reason = errno;
    error = std::string(operation) + ": " + std::strerror(reason);
}

// Translate the numeric baud rate to a termios constant.
speed_t BaudConstant(unsigned baud)
{
    switch (baud) {
    case 75: return B75;
    case 150: return B150;
    case 300: return B300;
    case 1200: return B1200;
    case 2400: return B2400;
    case 4800: return B4800;
    case 9600: return B9600;
    case 19200: return B19200;
    default: return 0;
    }
}

// Distinguish a non-blocking retry from an error that ends the transfer.
SerialIo TransferResult(ssize_t result, const char* operation)
{
    if (result == 1) return SerialIo::Complete;
    if (result == 0 || errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return SerialIo::Pending;
    SetError(operation);
    return SerialIo::Failed;
}
}

// Open a non-blocking host serial device and save its previous settings.
bool OpenPosixSerial(const char* path)
{
    ClosePosixSerial();
    error.clear();
    fd = open(path, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        SetError("Open serial device");
        return false;
    }
    if (tcgetattr(fd, &original) == 0) return true;
    SetError("Read serial device settings");
    close(fd);
    fd = -1;
    return false;
}

// Connect a non-blocking serial stream over TCP, optionally using IP232 framing.
bool OpenTcpSerial(const char* host, unsigned port, bool ip232)
{
    ClosePosixSerial();
    error.clear();
    addrinfo hints{};
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    addrinfo* addresses = nullptr;
    const auto service = std::to_string(port);
    const int lookup = getaddrinfo(host, service.c_str(), &hints, &addresses);
    if (lookup != 0) {
        error = std::string("Resolve TCP serial host: ") + gai_strerror(lookup);
        return false;
    }

    using namespace std::chrono;
    const auto deadline = steady_clock::now() + milliseconds(1500);
    int reason = ETIMEDOUT;
    for (auto* address = addresses; address; address = address->ai_next) {
        const auto timeLeft = duration_cast<milliseconds>(deadline - steady_clock::now()).count();
        if (timeLeft <= 0) break;
        const int connection = socket(address->ai_family, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
                                      address->ai_protocol);
        if (connection < 0) {
            reason = errno;
            continue;
        }
        reason = 0;
        if (connect(connection, address->ai_addr, address->ai_addrlen) < 0) {
            reason = errno;
            if (reason == EINPROGRESS) {
                pollfd pollConnection{connection, POLLOUT, 0};
                const int ready = poll(&pollConnection, 1, static_cast<int>(timeLeft));
                if (ready > 0) {
                    socklen_t length = sizeof(reason);
                    if (getsockopt(connection, SOL_SOCKET, SO_ERROR, &reason, &length) < 0)
                        reason = errno;
                } else {
                    reason = ready == 0 ? ETIMEDOUT : errno;
                }
            }
        }
        if (!reason) {
            fd = connection;
            tcpSerial = true;
            ip232State.enabled = ip232;
            break;
        }
        close(connection);
    }
    freeaddrinfo(addresses);
    if (tcpSerial) return true;
    errno = reason;
    SetError("Connect TCP serial");
    return false;
}

// Restore any original terminal settings and close the active descriptor.
void ClosePosixSerial()
{
    if (fd < 0) return;
    if (!tcpSerial) tcsetattr(fd, TCSANOW, &original);
    close(fd);
    fd = -1;
    tcpSerial = false;
    ip232State = {};
}

// Set the baud rate, framing, and flow control for the host serial port.
bool ConfigurePosixSerial(unsigned baud, unsigned dataBits, unsigned stopBits, unsigned parity, bool hardwareFlow)
{
    if (tcpSerial) return true;
    const auto speed = BaudConstant(baud);
    if (fd < 0 || !speed) {
        error = "Unsupported serial baud rate or closed device";
        return false;
    }

    auto attributes = original;
    cfmakeraw(&attributes);
    attributes.c_cflag &= ~(CSIZE | PARENB | PARODD | CSTOPB | CRTSCTS);
    attributes.c_cflag |= CLOCAL | CREAD | (dataBits == 7 ? CS7 : CS8);
    if (hardwareFlow) attributes.c_cflag |= CRTSCTS;
    if (stopBits == 2) attributes.c_cflag |= CSTOPB;
    if (parity) attributes.c_cflag |= PARENB;
    if (parity == 1) attributes.c_cflag |= PARODD;
    attributes.c_cc[VMIN] = 1;
    attributes.c_cc[VTIME] = 0;
    if (cfsetispeed(&attributes, speed) == 0 && cfsetospeed(&attributes, speed) == 0 &&
        tcsetattr(fd, TCSANOW, &attributes) == 0)
        return true;
    SetError("Configure serial device");
    return false;
}

// Queue an RTS change for the next IP232 write.
void QueueIp232Rts(bool asserted)
{
    if (ip232State.enabled) ip232State.queuedRts = asserted;
}

// Return the peer readiness flag reported by IP232 control bytes.
bool Ip232PeerReady()
{
    return ip232State.peerReady;
}

// Complete any partially sent IP232 frame before starting the next one.
SerialIo ServiceIp232Rts()
{
    if (ip232State.dataSuffixPending) return SerialIo::Pending;
    if (ip232State.rtsSuffix >= 0) {
        const auto value = static_cast<unsigned char>(ip232State.rtsSuffix);
        const auto result = TransferResult(send(fd, &value, 1, MSG_NOSIGNAL), "Write IP232 RTS");
        if (result != SerialIo::Complete) return result;
        ip232State.rtsSuffix = -1;
    }
    if (ip232State.queuedRts < 0) return SerialIo::Complete;
    const unsigned char frame[] = {255, static_cast<unsigned char>(ip232State.queuedRts)};
    const auto sent = send(fd, frame, sizeof(frame), MSG_NOSIGNAL);
    if (sent == 2) {
        ip232State.queuedRts = -1;
        return SerialIo::Complete;
    }
    if (sent == 1) {
        ip232State.rtsSuffix = ip232State.queuedRts;
        ip232State.queuedRts = -1;
        return SerialIo::Pending;
    }
    return TransferResult(sent, "Write IP232 RTS");
}

// Read one guest data byte, consuming IP232 control bytes internally.
SerialIo ReadPosixSerial(unsigned char& value)
{
    if (!tcpSerial) return TransferResult(read(fd, &value, 1), "Read serial device");
    // Consume modem-control bytes locally and bound the work done in one poll.
    for (int count = 0; count < 64; ++count) {
        const auto received = recv(fd, &value, 1, 0);
        if (received == 0) {
            error = "TCP serial peer disconnected";
            return SerialIo::Failed;
        }
        const auto result = TransferResult(received, "Read TCP serial");
        if (result != SerialIo::Complete || !ip232State.enabled) return result;
        if (ip232State.receivedEscape) {
            ip232State.receivedEscape = false;
            if (value == 255) return SerialIo::Complete;
            if (value <= 1) ip232State.peerReady = value == 1;
        } else if (value == 255) {
            ip232State.receivedEscape = true;
        } else {
            return SerialIo::Complete;
        }
    }
    return SerialIo::Pending;
}

// Send one guest data byte and escape it when required by IP232.
SerialIo WritePosixSerial(unsigned char value)
{
    if (!tcpSerial) return TransferResult(write(fd, &value, 1), "Write serial device");
    if (!ip232State.enabled) return TransferResult(send(fd, &value, 1, MSG_NOSIGNAL), "Write TCP serial");
    if (ip232State.dataSuffixPending) {
        const unsigned char suffix = 255;
        const auto result = TransferResult(send(fd, &suffix, 1, MSG_NOSIGNAL), "Write IP232 data");
        if (result == SerialIo::Complete) ip232State.dataSuffixPending = false;
        return result;
    }
    const auto control = ServiceIp232Rts();
    if (control != SerialIo::Complete) return control;
    if (!Ip232PeerReady()) return SerialIo::Pending;
    if (value != 255) return TransferResult(send(fd, &value, 1, MSG_NOSIGNAL), "Write IP232 data");
    const unsigned char frame[] = {255, 255};
    const auto sent = send(fd, frame, sizeof(frame), MSG_NOSIGNAL);
    if (sent == 2) return SerialIo::Complete;
    if (sent == 1) {
        ip232State.dataSuffixPending = true;
        return SerialIo::Pending;
    }
    return TransferResult(sent, "Write IP232 data");
}

// Return the last host serial error message.
const char* PosixSerialError()
{
    return error.c_str();
}
