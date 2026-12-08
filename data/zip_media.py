# SPDX-License-Identifier: GPL-2.0-or-later
"""List and extract one supported member of a BeebEmMint media archive."""

import json
import stat
import sys
from pathlib import Path, PurePosixPath
from zipfile import BadZipFile, ZipFile
from zlib import error as ZlibError


MAX_ARCHIVE = 256 * 1024 * 1024
MAX_MEMBER = 32 * 1024 * 1024
MAX_ENTRIES = 4096
EXTENSIONS = {
    "disc": {".ssd", ".dsd", ".fsd", ".adf", ".adl", ".img"},
    "tape": {".uef", ".csw"},
}


def member_name(entry):
    return entry.filename.replace("\\", "/")


def supported(entry, kind):
    name = member_name(entry)
    path = PurePosixPath(name)
    mode = stat.S_IFMT(entry.external_attr >> 16) if entry.create_system == 3 else 0
    return (
        0 < entry.file_size <= MAX_MEMBER
        and not name.endswith("/")
        and not entry.flag_bits & 1
        and mode in (0, stat.S_IFREG)
        and len(name) <= 512
        and len(path.name.encode("utf-8")) <= 200
        and path.suffix.lower() in EXTENSIONS[kind]
        and not path.is_absolute()
        and ".." not in path.parts
        and not path.parts[0].endswith(":")
        and path.parts[0] != "__MACOSX"
        and all(ord(char) >= 32 for char in name)
    )


def main(args):
    action, kind, filename, *selection = args
    if Path(filename).stat().st_size > MAX_ARCHIVE:
        raise ValueError("ZIP archives are limited to 256 MiB.")
    with ZipFile(filename) as archive:
        entries = archive.infolist()
        if len(entries) > MAX_ENTRIES:
            raise ValueError("The ZIP contains too many entries.")
        if action == "list":
            print(json.dumps([{"index": i, "name": member_name(entry)}
                              for i, entry in enumerate(entries) if supported(entry, kind)]))
            return
        index, name, target = selection
        index = int(index)
        if action != "extract" or not 0 <= index < len(entries):
            raise ValueError("The selected ZIP member is unavailable.")
        entry = entries[index]
        if member_name(entry) != name or not supported(entry, kind):
            raise ValueError("The selected ZIP member is unavailable.")
        written = 0
        with archive.open(entry) as source, Path(target).open("xb") as output:
            while chunk := source.read(65536):
                written += len(chunk)
                if written > entry.file_size or written > MAX_MEMBER:
                    raise ValueError("The ZIP member exceeds its declared size.")
                output.write(chunk)
        if written != entry.file_size:
            raise ValueError("The ZIP member could not be read completely.")


if __name__ == "__main__":
    try:
        main(sys.argv[1:])
    except (BadZipFile, OSError, ValueError, KeyError, RuntimeError, NotImplementedError, ZlibError) as error:
        sys.exit(str(error))
