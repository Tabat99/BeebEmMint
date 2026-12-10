## BeebEmMint 
**by mjd** 

BeebEmMint is a native Linux Mint port of **BeebEm 4.23**, the BBC Micro and BBC Master Series emulator. The port uses Qt 6 and SDL3 to bring BeebEm’s familiar menus, hardware controls, and debugger to Linux Mint. X11 is the primary target, with Wayland support also available.

<a href="BeebEmMint-01.png"><img src="BeebEmMint-01.png" alt="Main BeebEmMint window" width="760"></a>


## First launch and media

One large distinction between BeebEm and BeebEmMint is that BeebEmMint ships without BBC ROMs, disc images, or tape images. You can obtain these from the Windows BeebEm 4.23 ZIP from the [BeebEm website](http://www.mkw.me.uk/beebem/). The site also has a [BBC Micro software page](http://www.mkw.me.uk/beebem/software.html) for additional disc and tape images.

1. Download and unpack/unzip the **ZIP distribution** of BeebEm 4.23.
2. Launch **BeebEmMint**. When the required ROMs are missing, a **ROM Files Needed** dialogue pop up offering an **Import BeebEm Folder…** option.
3. Click that then select the unpacked BeebEm folder or its `UserData` folder.
4. BeebEmMint copies the available ROMs and media into its own user-data folders, under `~/BeebEmMint` by default. Existing files are kept.

You can also import later through **File > Import > Import BeebEm Folder…**, or use the same menu to import individual ROM, disc, and tape images.

<a href="BeebEmMint-02.png"><img src="BeebEmMint-02.png" alt="Import options" width="360"></a>


## What BeebEmMint adds

- **Linux desktop integration.** A themed Qt interface and an **F11** fullscreen toggle.

- **ZIP media loading.** Choose a floppy disc or UEF/CSW tape from a ZIP archive, including entries in subfolders. The selected image opens read-only from RAM-backed storage. Hard-drive ZIP imports run in the background. ZIP handling uses native code through libarchive.

- **Recent media** Remembers recently used media (.ssd etc) file for quic loading (located under the File menu)

- **"JIM" 1MHz memory boards** Ability to add a paged 64KB, 16MB or 4GB memory 1MHz port card mapped in the JIM I/O and controlled from FRED addresses &FCFF, &FCFE-&FCFF, &FCFD-&FCFF respectively. Write the desired page number to &FCFF (for 64KB), &FCFE-&FCFF (for 16MB), &FCFD-&FCFF (for 4GB), read/write &FD00–&FDFF as RAM. Accessible through the Hardware > JIM paged RAM Cards menu.

<a href="BeebEmMint-06.png"><img src="BeebEmMint-06.png" alt="Command line options" width="360"></a>

- **Flexible launch options.** Mount discs in either drive, Shift-Boot a disc with `--run`, suppress the startup display with `--bootskip`, or run a text script at the BASIC prompt with `--exec`. Use `--autoconfig` for reusable launch settings, and set the model, second processor, ROMs, and sideways RAM from the command line. For a full list use `--help`

<a href="BeebEmMint-05.png"><img src="BeebEmMint-05.png" alt="Command line options" width="760"></a>

- **Browse saved states** List saved states and restore them from one management window. Located under the File menu.

- **Hardware Summary icon** Small icon in the top right which, when the mouse hovers over it, displays a summary of which hartdware items are enabled.

- **Drag & drop mount disc, roms and tape images**  Drag and drop disc, rom and tape images directly into the main window and have them auto mount. Holding SHIFT while doing this with a disc image mounts to drive 1, holding CTRL mounts to drive 0. Otherwise user is prompted. For ROMS user is prompted as to which rom slot to mount to.

- **Import media wizard** Found under the File > Import menu, it permits the easy import of disc images, roms and tapes into BeebEmMint

- **Keyboard and clipboard options.** Swap selected characters for games, enable right-click paste, or copy text by dragging-grouping a selection. The mouse clipboard actions are optional and support confirmation. These are disabled by default but can be enabled under Edit menu.

<a href="BeebEmMint-03.png"><img src="BeebEmMint-03.png" alt="New mouse copy/paste options" width="360"></a>

Also (for those many games which use Z X / : (such as Repton)) an option to swap the keyboard apostrophe and colon keys under Options so SHIFT + ; is now not needed to walk upwards in the game.
The command line also has an --keyswap option which will do this with any other key pair.

<a href="BeebEmMint-04.png"><img src="BeebEmMint-04.png" alt="Key remap" width="360"></a>

- **Linux packaging.** Build an AppImage, a Debian package, or both using the included installer builder.

See **Help → Command line options** for the complete list of switches, and **Help > Changes** for the list of changes in the port.

## Build on Linux Mint

From the project directory, run:

```bash
bash ./install_dependencies.sh
bash ./build.sh
./build/BeebEmMintQt
```

For AppImage or DEB packaging, run `bash ./install_dependencies.sh --packaging`, then `bash ./build_AppImage.sh`.

## Licence and acknowledgements

BeebEmMint is released under the GNU General Public License, version 2 or, at your option, any later version. See [COPYRIGHT.txt](COPYRIGHT.txt) for the licence and original notices.

**Thank you** to David Alan Gilbert and everyone who has developed, maintained, tested, and documented BeebEm over the years. This port is built on your work, and it’s a pleasure to help keep the BBC Micro and Master accessible on another desktop. See **Help → Acknowledgements** for the BeebEm contributor credits.
