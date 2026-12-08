# SPDX-License-Identifier: GPL-2.0-or-later
"""Copy supported BeebEm hard drive images into an empty staging directory."""

import shutil
import stat
import sys
from pathlib import Path, PurePosixPath
from zipfile import BadZipFile, ZipFile
from zlib import error as ZlibError


def import_images(archive_path, destination):
    with ZipFile(archive_path) as archive:
        names = {f"scsi{drive}.{ext}" for drive in range(4) for ext in ("dat", "dsc")}
        names.update(f"ide{drive}.dat" for drive in range(4))
        names.add("sasi0.dat")
        drives = {}
        for entry in archive.infolist():
            path = PurePosixPath(entry.filename)
            name = path.name.lower()
            if name not in names:
                continue
            if path.is_absolute() or ".." in path.parts or entry.is_dir():
                raise ValueError(f"Invalid Hard drive image path: {entry.filename}")
            file_type = stat.S_IFMT(entry.external_attr >> 16)
            if file_type not in (0, stat.S_IFREG):
                raise ValueError(f"Hard drive image is not a regular file: {entry.filename}")
            if name in drives:
                raise ValueError(f"More than one file matches {name}")
            if entry.file_size > (512 * 1024 * 1024 if name.endswith(".dat") else 4096):
                raise ValueError(f"Hard drive image or descriptor is too large: {entry.filename}")
            drives[name] = entry

        images = [name for name in sorted(drives) if name.endswith(".dat")]
        if not images:
            raise ValueError("The ZIP contains no BeebEm SCSI, SASI or IDE images.")

        for image in images:
            for name in (image, image[:-4] + ".dsc"):
                if name not in drives:
                    continue
                with archive.open(drives[name]) as source, (destination / name).open("xb") as target:
                    shutil.copyfileobj(source, target)


if __name__ == "__main__":
    try:
        import_images(sys.argv[1], Path(sys.argv[2]))
    except (BadZipFile, OSError, ValueError, RuntimeError, ZlibError) as error:
        sys.exit(str(error))
