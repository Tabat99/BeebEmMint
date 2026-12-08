// SPDX-License-Identifier: GPL-2.0-or-later
// Declares the non-blocking host serial interface and its transfer results.

#pragma once

// Pending tells the emulator to retry on a later poll.
enum class SerialIo { Complete, Pending, Failed };

// Open a non-blocking host serial device and save its previous settings.
bool OpenPosixSerial(const char* path);
// Connect a non-blocking serial stream over TCP, optionally using IP232 framing.
bool OpenTcpSerial(const char* host, unsigned port, bool ip232 = false);
// Queue an RTS change for the next IP232 write.
void QueueIp232Rts(bool asserted);
// Send the pending IP232 RTS frame without interrupting another partial frame.
SerialIo ServiceIp232Rts();
// Return the peer readiness flag reported by IP232 control bytes.
bool Ip232PeerReady();
// Restore any original terminal settings and close the active descriptor.
void ClosePosixSerial();
// Set the baud rate, framing, and flow control for the host serial port.
bool ConfigurePosixSerial(unsigned baud, unsigned dataBits, unsigned stopBits, unsigned parity, bool hardwareFlow = false);
// Read one guest data byte, consuming IP232 control bytes internally.
SerialIo ReadPosixSerial(unsigned char& value);
// Send one guest data byte and escape it when required by IP232.
SerialIo WritePosixSerial(unsigned char value);
// Return the last host serial error message.
const char* PosixSerialError();
