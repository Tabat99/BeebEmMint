/****************************************************************
BeebEm - BBC Micro and Master 128 Emulator
Copyright (C) 2009  Mike Wyatt

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public
License along with this program; if not, write to the Free
Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
Boston, MA  02110-1301, USA.
****************************************************************/

//
// BeebEm Disc Edit - file import/export
//
// Mike Wyatt - Mar 2009
//

#ifdef _WIN32
#include <windows.h>
#else
#include "Host.h"
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "DiscEdit.h"
#include "DiscInfo.h"
#include "FileUtils.h"
#include "StringUtils.h"

/****************************************************************************/

static int DFS_LENGTH_TO_SECTORS(int Length)
{
	return ((int)Length + DFS_SECTOR_SIZE - 1) / DFS_SECTOR_SIZE;
}

/****************************************************************************/

static void strip_trailing_spaces(char *str)
{
	size_t l = strlen(str);

	while (l > 0 && str[l - 1] == ' ')
	{
		str[l - 1] = 0;
		l--;
	}
}

/****************************************************************************/

std::string BeebToLocalFileName(const std::string& BeebFileName)
{
	std::string FileName;

	for (std::string::size_type i = 0; i != BeebFileName.size(); i++)
	{
		char c = BeebFileName[i];

		if (!isprint(static_cast<unsigned char>(c)) ||
		    c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
		    c == '"' || c == '<'  || c == '>' || c == '|')
		{
			c = '_';
		}

		FileName += c;
	}

	return FileName;
}

/****************************************************************************/

static bool MakeBeebFileName(char* DFSName, const char* FileName)
{
	int j = 0;

	if (strlen(FileName) >= 3 && FileName[1] == '.')
	{
		DFSName[0] = static_cast<char>(toupper(static_cast<unsigned char>(FileName[0])));
		DFSName[1] = '.';
		j = 2;
	}
	else
	{
		strcpy(DFSName, "$.");
		j = 0;
	}

	int i = 0;

	while (i < DFS_MAX_NAME_LEN && FileName[j] != 0)
	{
		char c = static_cast<char>(toupper(static_cast<unsigned char>(FileName[j])));

		if ((c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') ||
		    c == '!' || c == '$' || c == '%' || c == '^' || c == '&' || c == '(' || c == ')' ||
		    c == '_' || c == '-' || c == '=' || c == '+' || c == '[' || c == ']' || c == '{' ||
		    c == '}' || c == '@' || c == '#' || c == '~' || c == ',')
		{
			DFSName[i + 2] = c;
			i++;
		}

		j++;
	}

	DFSName[i + 2] = 0;
	return i != 0;
}

/****************************************************************************/

static void dfs_get_files_from_cat(const unsigned char *sect0,
                                   const unsigned char *sect1,
                                   int numFiles,
                                   DFS_FILE_ATTR *attrs)
{
	for (int i = 0; i < numFiles; ++i)
	{
		// Reverse order so files are in start sector order
		int offset = (numFiles - i) * 8;
		memcpy(attrs[i].filename, sect0 + offset, 7);
		attrs[i].filename[7] = 0;
		strip_trailing_spaces(attrs[i].filename);
		attrs[i].directory   = sect0[offset + 7] & 0x7f;
		attrs[i].locked      = (sect0[offset + 7] & 0x80) ? true : false;
		unsigned char c = sect1[offset + 6];
		attrs[i].loadAddr    = sect1[offset]     + (sect1[offset + 1] << 8) + ((c & 0x0c) ? 0xffff0000 : 0);
		attrs[i].execAddr    = sect1[offset + 2] + (sect1[offset + 3] << 8) + ((c & 0xc0) ? 0xffff0000 : 0);
		attrs[i].length      = sect1[offset + 4] + (sect1[offset + 5] << 8) + ((c & 0x30) << 12);
		attrs[i].startSector = sect1[offset + 7] + ((c & 0x03) << 8);
	}
}

/****************************************************************************/

bool dfs_get_catalogue(const char *szDiscFile,
                       int numSides,
                       int side,
                       DFS_DISC_CATALOGUE *dfsCat)
{
	bool success = true;

	FILE* fd = fopen(szDiscFile, "rb");

	if (fd == nullptr)
	{
		success = false;
	}
	else
	{
		bool DoubleSidedSSD = IsDoubleSidedSSD(szDiscFile, fd);

		int catOffset = 0;

		if (numSides == 2 && side == 1)
		{
			if (DoubleSidedSSD)
			{
				// Tracks are not interleaved, so side 2 appears after side 1
				catOffset = 80 * DFS_SECTORS_PER_TRACK * DFS_SECTOR_SIZE;
			}
			else
			{
				// Tracks are interleaved in a double sided disc image
				catOffset = DFS_SECTORS_PER_TRACK * DFS_SECTOR_SIZE;
			}
		}

		if (fseek(fd, catOffset, SEEK_SET) != 0)
		{
			success = false;
		}
		else
		{
			unsigned char buffer[DFS_SECTOR_SIZE * 4];
			memset(buffer, 0, DFS_SECTOR_SIZE * 4);

			if (fread(buffer, 1, DFS_SECTOR_SIZE * 4, fd) < DFS_SECTOR_SIZE * 2)
			{
				success = false;
			}
			else
			{
				memset(dfsCat, 0, sizeof(DFS_DISC_CATALOGUE));
				memcpy(dfsCat->title, buffer, 8);
				memcpy(dfsCat->title + 8, buffer + DFS_SECTOR_SIZE, 4);
				strip_trailing_spaces(dfsCat->title);

				dfsCat->numWrites  = buffer[DFS_SECTOR_SIZE + 4];
				dfsCat->numFiles   = buffer[DFS_SECTOR_SIZE + 5] / 8;
				dfsCat->numSectors = ((buffer[DFS_SECTOR_SIZE + 6] & 3) << 8) + buffer[DFS_SECTOR_SIZE + 7];
				dfsCat->bootOpts   = (buffer[DFS_SECTOR_SIZE + 6] >> 4) & 3;

				// Read first 31 files
				dfs_get_files_from_cat(buffer, buffer + DFS_SECTOR_SIZE, dfsCat->numFiles, dfsCat->fileAttrs);

				// Check for a Watford DFS 62 file catalogue
				int i;

				for (i = DFS_SECTOR_SIZE * 2; i < DFS_SECTOR_SIZE * 2 + 8; ++i)
				{
					if (buffer[i] != 0xAA)
						break;
				}

				if (i == DFS_SECTOR_SIZE * 2 + 8)
				{
					dfsCat->watford62 = true;

					// Total number of sectors is in second catalogue
					dfsCat->numSectors = ((buffer[DFS_SECTOR_SIZE * 3 + 6] & 3) << 8) +
					                     buffer[DFS_SECTOR_SIZE * 3 + 7];

					i = buffer[DFS_SECTOR_SIZE * 3 + 5] / 8;
					dfs_get_files_from_cat(buffer + DFS_SECTOR_SIZE * 2, buffer + DFS_SECTOR_SIZE * 3,
					                       i, &dfsCat->fileAttrs[dfsCat->numFiles]);
					dfsCat->numFiles += i;
				}
			}
		}

		fclose(fd);
	}

	return success;
}

/****************************************************************************/

bool dfs_export_file(const char *szDiscFile,
                     int numSides,
                     int side,
                     const DFS_FILE_ATTR* attr,
                     const char *szLocalFileName,
                     char *szErrStr)
{
	bool success = true;
	unsigned char buffer[DFS_SECTOR_SIZE];

	FILE *discfd = fopen(szDiscFile, "rb");

	if (discfd == nullptr)
	{
		snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to open disc file:\n  %s", szDiscFile);
		return false;
	}

	FILE* filefd = fopen(szLocalFileName, "wb");

	if (filefd == NULL)
	{
		snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to open file for writing:\n  %s", szLocalFileName);
		success = false;
	}
	else
	{
		bool DoubleSidedSSD = IsDoubleSidedSSD(szDiscFile, discfd);

		// Export the data
		int sector = attr->startSector;
		size_t len = (size_t)attr->length;
		int offset;
		int track;

		while (success && len > 0)
		{
			// Calc file offset for next sector
			if (numSides == 1)
			{
				offset = sector * DFS_SECTOR_SIZE;
			}
			else
			{
				if (DoubleSidedSSD)
				{
					offset = side * 80 * DFS_SECTORS_PER_TRACK * DFS_SECTOR_SIZE;
					offset += sector * DFS_SECTOR_SIZE;
				}
				else
				{
					track = sector / DFS_SECTORS_PER_TRACK;
					offset = (track * 2 + side) * DFS_SECTORS_PER_TRACK;
					offset += (sector % DFS_SECTORS_PER_TRACK);
					offset *= DFS_SECTOR_SIZE;
				}
			}

			// Read next sector
			size_t n = len < DFS_SECTOR_SIZE ? len : DFS_SECTOR_SIZE;

			if (fseek(discfd, offset, SEEK_SET) != 0 ||
			    fread(buffer, 1, n, discfd) != n)
			{
				snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to read data from:\n  %s", szDiscFile);
				success = false;
			}
			else
			{
				// Export to file
				if (fwrite(buffer, 1, n, filefd) != n)
				{
					snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to write data to:\n  %s", szLocalFileName);
					success = false;
				}
			}

			sector++;
			len -= n;
		}

		if (fclose(filefd) != 0)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to flush export file:\n  %s", szLocalFileName);
			success = false;
		}

		if (success)
		{
			// Create INF file
			std::string InfFileName = szLocalFileName + std::string(".inf");

			filefd = fopen(InfFileName.c_str(), "wb");

			if (filefd == NULL)
			{
				snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to open file for writing:\n  %s", InfFileName.c_str());
				success = false;
			}
			else
			{
				const int written = fprintf(filefd, "%c.%-7s %06X %06X %06X\n",
				        attr->directory,
				        attr->filename,
				        attr->loadAddr & 0xffffff,
				        attr->execAddr & 0xffffff,
				        attr->length);
				const int closed = fclose(filefd);
				if (written < 0 || closed != 0)
				{
					snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to write INF file:\n  %s", InfFileName.c_str());
					success = false;
				}
			}
		}
	}

	fclose(discfd);

	return success;
}

/****************************************************************************/

static void dfs_write_files_to_cat(unsigned char *sect0,
                                   unsigned char *sect1,
                                   int numFiles,
                                   DFS_FILE_ATTR *attrs)
{
	for (int i = 0; i < numFiles; ++i)
	{
		// Reverse order so files are in reverse start sector order
		int offset = (numFiles - i) * 8;

		memcpy(sect0 + offset, attrs[i].filename, 7);
		for (int j = (int)strlen(attrs[i].filename); j < 7; ++j)
			sect0[offset + j] = ' ';

		sect0[offset + 7] = attrs[i].directory | (attrs[i].locked ? 0x80 : 0);

		unsigned char c = 0;

		sect1[offset] = attrs[i].loadAddr & 0xff;
		sect1[offset + 1] = (attrs[i].loadAddr >> 8) & 0xff;
		c |= ((attrs[i].loadAddr >> 16) & 0x3) << 2;

		sect1[offset + 2] = attrs[i].execAddr & 0xff;
		sect1[offset + 3] = (attrs[i].execAddr >> 8) & 0xff;
		c |= ((attrs[i].execAddr >> 16) & 0x3) << 6;

		sect1[offset + 4] = attrs[i].length & 0xff;
		sect1[offset + 5] = (attrs[i].length >> 8) & 0xff;
		c |= ((attrs[i].length >> 16) & 0x3) << 4;

		sect1[offset + 7] = attrs[i].startSector & 0xff;
		c |= ((attrs[i].startSector >> 8) & 0x3);

		sect1[offset + 6] = c;
	}
}

/****************************************************************************/

bool dfs_import_file(const char *szDiscFile,
                     int numSides,
                     int side,
                     DFS_DISC_CATALOGUE *dfsCat,
                     const char *szFile,
                     const char *szImportFolder,
                     char *szErrStr)
{
	bool success = true;

	char dfsname[DFS_MAX_NAME_LEN + 3];
	int startSector = 0;
	int catIndex = 0;
	int i;
	unsigned char buffer[DFS_SECTOR_SIZE * 4];

	DFS_FILE_ATTR *attrs = dfsCat->fileAttrs;

	// Open the DFS disc
	FILE *discfd = fopen(szDiscFile, "rb+");

	if (discfd == NULL)
	{
		snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to open disc file for writing:\n  %s", szDiscFile);
		return false;
	}

	// Build file names
	const auto filenamePath = AppendPath(std::string(szImportFolder), szFile);
	auto infnamePath = filenamePath + ".inf";
	if (!FileExists(infnamePath.c_str()) && FileExists((filenamePath + ".INF").c_str()))
		infnamePath = filenamePath + ".INF";
	const char* filename = filenamePath.c_str();
	const char* infname = infnamePath.c_str();
	const bool doubleSidedSSD = IsDoubleSidedSSD(szDiscFile, discfd);

	// Read .INF file
	int loadAddr = 0;
	int execAddr = 0;
	int fileLen = -1;

	FILE* filefd = fopen(infname, "rb");

	if (filefd != NULL)
	{
		unsigned int load = 0, exec = 0;
		if (fscanf(filefd, "%9s %X %X", dfsname, &load, &exec) < 1 ||
		    strlen(dfsname) < 3 || dfsname[1] != '.' || !isprint(static_cast<unsigned char>(dfsname[0])))
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to read file attributes from:\n  %s", infname);
			success = false;
		}

		loadAddr = static_cast<int>(load);
		execAddr = static_cast<int>(exec);
		fclose(filefd);
	}
	else
	{
		// No .INF file, construct dfsname
		memset(dfsname, 0, sizeof(dfsname));

		success = MakeBeebFileName(dfsname, szFile);

		if (!success)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to create DFS file name for:\n  %s", szFile);
		}
	}

	if (success)
	{
		// Determine file len
		filefd = fopen(filename, "rb");

		if (filefd == NULL)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to open file:\n  %s", filename);
			success = false;
		}
		else
		{
			fseek(filefd, 0, SEEK_END);
			fileLen = ftell(filefd);
			fclose(filefd);
		}

		if (fileLen < 0)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to determine file length:\n  %s", filename);
			success = false;
		}
		else if (fileLen >= 0x80000)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "File too large to import:\n  %s", filename);
			success = false;
		}
	}

	if (success)
	{
		// Search catalogue for existing file with same name
		for (i = 0; i < dfsCat->numFiles; ++i)
		{
			if (toupper(static_cast<unsigned char>(attrs[i].directory)) == toupper(static_cast<unsigned char>(dfsname[0])) &&
			    StrCaseCmp(attrs[i].filename, dfsname + 2) == 0)
			{
				if (attrs[i].locked)
				{
					snprintf(szErrStr, DFS_ERROR_SIZE, "Cannot replace locked DFS file %s", dfsname);
					success = false;
					break;
				}
				// Delete the file.
				memmove(&attrs[i], &attrs[i+1],
				        sizeof(DFS_FILE_ATTR) * (dfsCat->numFiles - i - 1));
				dfsCat->numFiles--;
				break;
			}
		}
	}

	if (success)
	{
		// Check for space in the catalogue
		if ((dfsCat->watford62 && dfsCat->numFiles >= 62) ||
		    (!dfsCat->watford62 && dfsCat->numFiles >= 31))
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Catalogue full, cannot import %s", szFile);
			success = false;
		}
	}

	if (success)
	{
		// Search catalogue for suitable gap (catalogue is in startSector order)
		if (dfsCat->watford62)
			startSector = 4;
		else
			startSector = 2;

		int numSectors = DFS_LENGTH_TO_SECTORS(fileLen);

		for (i = 0; i < dfsCat->numFiles; ++i)
		{
			if ((attrs[i].startSector - startSector) >= numSectors)
			{
				// Found a gap large enough
				break;
			}
			else
			{
				startSector = attrs[i].startSector + DFS_LENGTH_TO_SECTORS(attrs[i].length);
			}
		}

		if (i == dfsCat->numFiles)
		{
			// Space at end of disc?
			if ((dfsCat->numSectors - startSector) < numSectors)
			{
				snprintf(szErrStr, DFS_ERROR_SIZE, "Insufficient space to import %s", szFile);
				success = false;
			}
		}

		catIndex = i;
	}

	if (success)
	{
		// Import the data
		filefd = fopen(filename, "rb");

		if (filefd == NULL)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to open file:\n  %s", filename);
			success = false;
		}
		else
		{
			int sector = startSector;
			size_t len = (size_t)fileLen;

			while (success && len > 0)
			{
				int offset;

				// Calc file offset for next sector
				if (numSides == 1 || doubleSidedSSD)
				{
					const int sideOffset = doubleSidedSSD ? side * 80 * DFS_SECTORS_PER_TRACK : 0;
					offset = (sector + sideOffset) * DFS_SECTOR_SIZE;
				}
				else
				{
					int track = sector / DFS_SECTORS_PER_TRACK;
					offset = (track * 2 + side) * DFS_SECTORS_PER_TRACK;
					offset += (sector % DFS_SECTORS_PER_TRACK);
					offset *= DFS_SECTOR_SIZE;
				}

				// Read next sector
				memset(buffer, 0, DFS_SECTOR_SIZE);

				size_t n = len < DFS_SECTOR_SIZE ? len : DFS_SECTOR_SIZE;

				if (fread(buffer, 1, n, filefd) != n)
				{
					snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to read data from:\n  %s", filename);
					success = false;
				}
				else
				{
					// Import to file
					if (fseek(discfd, offset, SEEK_SET) != 0 ||
					    fwrite(buffer, 1, DFS_SECTOR_SIZE, discfd) != DFS_SECTOR_SIZE)
					{
						snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to write data to:\n  %s", szDiscFile);
						success = false;
					}
				}

				sector++;
				len -= n;
			}

			fclose(filefd);
		}
	}

	if (success)
	{
		// Update the catalogue
		int offset = 0;

		if (numSides == 2 && side == 1)
		{
			offset = DFS_SECTORS_PER_TRACK * DFS_SECTOR_SIZE * (doubleSidedSSD ? 80 : 1);
		}

		if (fseek(discfd, offset, SEEK_SET) != 0)
		{
			snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to seek in file:\n  %s", szDiscFile);
			success = false;
		}
		else
		{
			memset(buffer, 0, DFS_SECTOR_SIZE * 4);
			size_t numSectors = dfsCat->watford62 ? 4 : 2;
			if (fread(buffer, 1, DFS_SECTOR_SIZE * numSectors, discfd) !=
			    (DFS_SECTOR_SIZE * numSectors))
			{
				snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to read catalogue from:\n  %s", szDiscFile);
				success = false;
			}
			else
			{
				// Add file to catalogue
				memmove(&attrs[catIndex+1], &attrs[catIndex],
				        sizeof(DFS_FILE_ATTR) * (dfsCat->numFiles - catIndex));
				strcpy(attrs[catIndex].filename, dfsname + 2);
				attrs[catIndex].directory = dfsname[0];
				attrs[catIndex].locked = false;
				attrs[catIndex].loadAddr = loadAddr;
				attrs[catIndex].execAddr = execAddr;
				attrs[catIndex].length = fileLen;
				attrs[catIndex].startSector = startSector;
				dfsCat->numFiles++;

				// Update catalogue sectors
				int n = (dfsCat->numFiles > 31) ? 31 : dfsCat->numFiles;
				buffer[DFS_SECTOR_SIZE + 5] = (unsigned char)(n * 8);
				++buffer[DFS_SECTOR_SIZE + 4];
				dfs_write_files_to_cat(buffer, buffer + DFS_SECTOR_SIZE, n, attrs);

				if (dfsCat->watford62)
				{
					n = (dfsCat->numFiles > 31) ? dfsCat->numFiles - 31 : 0;
					buffer[DFS_SECTOR_SIZE * 3 + 5] = (unsigned char)(n * 8);
					dfs_write_files_to_cat(buffer + DFS_SECTOR_SIZE * 2, buffer + DFS_SECTOR_SIZE * 3,
					                       n, &attrs[31]);
				}

				// Write catalogue sectors back to file
				if (fseek(discfd, offset, SEEK_SET) != 0)
				{
					snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to seek in file:\n  %s", szDiscFile);
					success = false;
				}
				else if (fwrite(buffer, 1, DFS_SECTOR_SIZE * numSectors, discfd) !=
				         (DFS_SECTOR_SIZE * numSectors))
				{
					snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to write catalogue to:\n  %s", szDiscFile);
					success = false;
				}
			}
		}
	}

	if (fclose(discfd) != 0)
	{
		snprintf(szErrStr, DFS_ERROR_SIZE, "Failed to flush disc file:\n  %s", szDiscFile);
		success = false;
	}

	if (!success)
	{
		// Re-read the catalogue from the disc image
		dfs_get_catalogue(szDiscFile, numSides, side, dfsCat);
	}

	return success;
}

/****************************************************************************/
