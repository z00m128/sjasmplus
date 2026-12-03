/*

  SjASMPlus Z80 Cross Compiler

  This is modified sources of SjASM by Aprisobal - aprisobal@tut.by

  Copyright (c) 2006 Sjoerd Mastijn

  This software is provided 'as-is', without any express or implied warranty.
  In no event will the authors be held liable for any damages arising from the
  use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it freely,
  subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not claim
	 that you wrote the original software. If you use this software in a product,
	 an acknowledgment in the product documentation would be appreciated but is
	 not required.

  2. Altered source versions must be plainly marked as such, and must not be
	 misrepresented as being the original software.

  3. This notice may not be removed or altered from any source distribution.

*/

// sjio.cpp

#include "sjdefs.h"
#include <set>

#include <fcntl.h>

namespace fs = std::filesystem;

static const fs::path EMPTY_PATH{""};
static const fs::path DOUBLE_DOT_PARENT{".."};
static constexpr char pathBadSlash = '\\';
static constexpr char pathGoodSlash = '/';

fs::path LaunchDirectory {};

static constexpr int LIST_EMIT_BYTES_BUFFER_SIZE = 1024 * 64;
static constexpr int DESTBUFLEN = 8192;

// ReadLine buffer and variables around
static char rlbuf[LINEMAX2 * 2];
static char * rlpbuf, * rlpbuf_end, * rlppos;
static bool colonSubline;
static int blockComment;

static int ListEmittedBytes[LIST_EMIT_BYTES_BUFFER_SIZE], nListBytes = 0;
static char WriteBuffer[DESTBUFLEN];
static int tape_seek = 0;
static int tape_length = 0;
static int tape_parity = 0x55;
static FILE* FP_tapout = NULL;
static FILE* FP_Input = nullptr, * FP_Output = nullptr, * FP_HEX = nullptr, * FP_RAW = nullptr;
static FILE* FP_ListingFile = NULL,* FP_ExportFile = NULL;
static aint WBLength = 0;

// map to archive all input files (to have stable valid c_str pointers of their filenames until exit)
// key: filename + delimiter info
// value: archived fullpath/basename ready to open or print
using files_in_map_t = std::map<const delim_string_t, const SInputFile>;	// input files per name
using dirs_in_map_t = std::map<const fs::path, files_in_map_t>;				// input files per current directory
using files_set_t = std::set<fs::path>;										// files store for --cleanonerror
					// std::unordered_set needs fs::path hash, which is part of standard in C++23

static void CloseBreakpointsFile();

std::string SInputFile::InitStr() {
	auto canonical = fs::exists(full) ? fs::canonical(full) : full.lexically_normal();
	switch(Options::FileVerbosity) {
		case Options::FNAME_LAUNCH_REL:
			{	// try relative to LaunchDirectory, if outside (starts with "../") then keep absolute
				auto relative = canonical.lexically_proximate(LaunchDirectory);
				if (relative.begin()->compare(DOUBLE_DOT_PARENT)) canonical = std::move(relative);
			}
			[[fallthrough]];
		case Options::FNAME_ABSOLUTE:
			return SJ_force_slash(canonical).u8string();
		case Options::FNAME_BASE:
		default:
			return canonical.filename().u8string();
	}
}


static files_set_t DeleteOnErrorFiles;

// candidate file for delete-on-error
void AddDeleteOnError(const fs::path & output_file) {
	std::error_code err;
	auto absolute = fs::absolute(output_file, err);
	if (err) return;
	auto canonical = fs::weakly_canonical(absolute, err);
	if (err) return;
	DeleteOnErrorFiles.insert(canonical);
}

// execute the deletion when 0 != exitCode
void DeleteOnError(int exitCode) {
	// check proposed exit code, if --cleanonerror is enabled and if there are any filenames
	if (0 == exitCode || !Options::DeleteOnError || DeleteOnErrorFiles.empty()) return;
	if (Options::OutputVerbosity <= OV_ALL) {
		_CERR "Deleting files on error (--cleanonerror):" _ENDL;
	}
	// check all recorded filenames and delete the existing ones (listing them with "all" output)
	std::error_code err;
	for (const auto & file : DeleteOnErrorFiles) {
		if (!FileExists(file)) continue;
		if (Options::OutputVerbosity <= OV_ALL) {
			_CERR " - " _CMDL file.u8string().c_str() _ENDL;
		}
		fs::remove(file, err);
	}
	DeleteOnErrorFiles.clear();
}

fs::path GetOutputFileName(char*& p) {
	auto str_name = GetDelimitedStringEx(p);	// read delimited filename string
	SJ_FixSlashes(str_name);					// convert backslashes *with* warning
	// prefix with output path and force slashes again (without warning)
	return SJ_force_slash(Options::OutPrefix / fs::u8path(str_name.first));
}

static bool isAnySlash(const char c) {
	return pathGoodSlash == c || pathBadSlash == c;
}

/**
 * @brief Check if the path does start with MS windows drive-letter and colon, but accepts
 * only absolute form with slash after colon, otherwise warns about relative way not supported.
 *
 * @param filePath p_filePath: filename to check
 * @return bool true if the filename contains drive-letter with ABSOLUTE path
 */
static bool isWindowsDrivePathStart(const char* filePath) {
	if (!filePath || !filePath[0] || ':' != filePath[1]) return false;
	const char driveLetter = toupper(filePath[0]);
	if (driveLetter < 'A' || 'Z' < driveLetter) return false;
	if (!isAnySlash(filePath[2])) {
		Warning("Relative file path with drive letter detected (not supported)", filePath, W_EARLY);
	}
	return true;
}

fullpath_ref_t GetInputFile(delim_string_t && in) {

	static dirs_in_map_t allArchivedInputFiles;
	static const SInputFile INPUT_FILE_STDIN(1);	// fake "<stdin>" string and empty path

	// check for special "empty" input value signalling <stdin>, return that instantly
	if (in.first.empty() && DT_COUNT == in.second) return INPUT_FILE_STDIN;

	// get current file's directory as base (use LaunchDirectory as fallback for stdin or zero level)
	fs::path CurrentDirectory = (fileNameFull && !fileNameFull->full.empty()) ? fileNameFull->full : LaunchDirectory;
	if (!fs::is_directory(CurrentDirectory)) CurrentDirectory.remove_filename();
	// make current directory canonical+relative to launchdir (avoid "..//"-like dupes in allArchivedInputFiles)
	CurrentDirectory = fs::canonical(CurrentDirectory).lexically_proximate(LaunchDirectory);

	// archive of all input files opened so far in the current directory (search results differ per current dir)
	files_in_map_t & archivedInputFiles = allArchivedInputFiles[CurrentDirectory];

	// if already archived, return archived full path
	SJ_FixSlashes(in);
	const auto lb = archivedInputFiles.lower_bound(in);
	if (archivedInputFiles.cend() != lb && lb->first == in) return lb->second;

	// !!! any warnings after this point must be W_EARLY, 2nd+ pass should use archived path = no warning !!!

	// not archived yet, look for the file somewhere...
	const fs::path name_in = fs::u8path(in.first);
	// no filename - return it as is (it's not valid for open)
	if (!name_in.has_filename()) {
		return archivedInputFiles.emplace_hint(lb, std::move(in), std::move(name_in))->second;
	}
	// absolute path or windows drive letter oddities - use it as is (even if not valid)
	if (name_in.is_absolute() || isWindowsDrivePathStart(in.first.c_str())) {
		return archivedInputFiles.emplace_hint(lb, std::move(in), std::move(name_in))->second;
	}
	// search include paths depending on delimiter and filename - first try current dir (except for "<name>")
	const auto current_dir_file = SJ_force_slash(CurrentDirectory / name_in);
	if (DT_ANGLE != in.second) {
		// force this as result for DT_COUNT delimiter (CLI argument filename => no searching)
		if (DT_COUNT == in.second || FileExists(current_dir_file)) {	// or if the file exists
			return archivedInputFiles.emplace_hint(lb, std::move(in), std::move(current_dir_file))->second;
		}
	}
	// search all include paths now
	for (auto incPath = Options::IncludeDirsList.crbegin(); incPath != Options::IncludeDirsList.crend(); ++incPath) {
		const auto dir_file = SJ_force_slash(*incPath / name_in);
		if (!FileExists(dir_file)) continue;
		return archivedInputFiles.emplace_hint(lb, std::move(in), std::move(dir_file))->second;
	}
	// still not found. Found or not, return current dir path, it's either that or missing
	// do NOT return it "as input was", because that's enforcing LaunchDir as include path,
	// even if explicitly removed by `--inc`
	return archivedInputFiles.emplace_hint(lb, std::move(in), std::move(current_dir_file))->second;
}

fullpath_ref_t GetInputFile(char*& p) {
	auto name_in = GetDelimitedStringEx(p);
	return GetInputFile(std::move(name_in));
}

void ConstructDefaultFilename(fs::path & dest, const char* ext, bool checkIfDestIsEmpty) {
	if (nullptr == ext || !ext[0]) exit(1);	// invalid arguments
	// if the destination buffer has already some content and check is requested, exit
	if (checkIfDestIsEmpty && !dest.empty()) return;
	// construct the new default name - search for explicit name in sourcefiles
	dest = "asm";		// use "asm" base if no explicit filename available
	for (const SSource & src : sourceFiles) {
		if (!src.fname[0]) continue;
		dest = fs::u8path(src.fname);
		break;
	}
	dest.replace_extension(ext);
}

void CheckRamLimitExceeded() {
	if (Options::IsLongPtr) return;		// in "longptr" mode with no device keep the address as is
	static bool notWarnedCurAdr = true;
	static bool notWarnedDisp = true;
	char buf[64];
	if (CurrentPass().CurAddress >= 0x10000) {
		if (LASTPASS == pass && notWarnedCurAdr) {
			SPRINTF2(buf, 64, "RAM limit exceeded 0x%X by %s",
					 (unsigned int)CurrentPass().CurAddress, DISP_NONE != CurrentPass().dispMode ? "DISP":"ORG");
			Warning(buf);
			notWarnedCurAdr = false;
		}
		if (DISP_NONE != CurrentPass().dispMode) CurrentPass().CurAddress &= 0xFFFF;	// fake DISP address gets auto-wrapped FFFF->0
	} else notWarnedCurAdr = true;
	if (DISP_NONE != CurrentPass().dispMode && CurrentPass().dispAddress >= 0x10000) {
		if (LASTPASS == pass && notWarnedDisp) {
			SPRINTF1(buf, 64, "RAM limit exceeded 0x%X by ORG", (unsigned int)CurrentPass().dispAddress);
			Warning(buf);
			notWarnedDisp = false;
		}
	} else notWarnedDisp = true;
}

void resolveRelocationAndSmartSmc(const aint immediateOffset, Relocation::EType minType) {
	// call relocation data generator to do its own errands
	Relocation::resolveRelocationAffected(immediateOffset, minType);
	// check smart-SMC functionality, if there is unresolved record to be set up
	if (INT_MAX == immediateOffset || sourcePosStack.empty()) return;
	const auto smartSmcIndex = CurrentPass().smartSmcIndex;
	if (0 == smartSmcIndex || smartSmcLines.size() < smartSmcIndex) return;
	auto & smartSmc = smartSmcLines.at(smartSmcIndex - 1);
	if (~0U != smartSmc.colBegin || smartSmc != sourcePosStack.back()) return;
	if (1 < sourcePosStack.back().colBegin) return;		// only first segment belongs to SMC label
	// record does match current line, resolve the smart offset
	smartSmc.colBegin = immediateOffset;
}

static aint destlen = 0;
static aint destinationSize = -1;

void WriteDest() {
	if (!WBLength) {
		return;
	}
	destlen += WBLength;
	if (FP_Output != NULL && (aint) fwrite(WriteBuffer, 1, WBLength, FP_Output) != WBLength) {
		Error("Write error (disk full?)", NULL, FATAL);
	}
	if (FP_RAW != NULL && (aint) fwrite(WriteBuffer, 1, WBLength, FP_RAW) != WBLength) {
		Error("Write error (disk full?)", NULL, FATAL);
	}

	if (FP_tapout)
	{
		int write_length = tape_length + WBLength > 65535 ? 65535 - tape_length : WBLength;

		if ( (aint)fwrite(WriteBuffer, 1, write_length, FP_tapout) != write_length) Error("Write error (disk full?)", NULL, FATAL);

		for (int i = 0; i < write_length; i++) tape_parity ^= WriteBuffer[i];
		tape_length += write_length;

		if (write_length < WBLength)
		{
			WBLength = 0;
			CloseTapFile();
			Error("Tape block exceeds maximal size");
		}
	}
	WBLength = 0;
}

void PrintHex(char* & dest, aint value, int nibbles) {
	if (nibbles < 1 || 8 < nibbles) ExitASM(33);	// invalid argument
	const char oldChAfter = dest[nibbles];
	const aint mask = (int(sizeof(aint)*2) <= nibbles) ? ~0L : (1L<<(nibbles*4))-1L;
	if (nibbles != SPRINTF2(dest, 16, "%0*X", nibbles, value&mask)) ExitASM(33);
	dest += nibbles;
	*dest = oldChAfter;
}

void PrintHex32(char*& dest, aint value) {
	PrintHex(dest, value, 8);
}

void PrintHexAlt(char*& dest, aint value)
{
	char buffer[24] = { 0 }, * bp = buffer;
	SPRINTF1(buffer, 24, "%04X", value);
	while (*bp) *dest++ = *bp++;
}

static char pline[4*LINEMAX];
static int listingLineNumberWidth = 1;

void UpdateListingLineNumberWidth(uint32_t maxSourceLine) {
	int width = 1;
	for (uint32_t threshold = 10; width < 5 && threshold <= maxSourceLine; threshold *= 10) ++width;
	listingLineNumberWidth = std::max(listingLineNumberWidth, width);
}

// buffer must be at least 4*LINEMAX chars long
void PrepareListLine(char* buffer, aint hexadd, bool markReplay)
{
	////////////////////////////////////////////////////
	// Line numbers to 1 to 99999 are supported only  //
	// For more lines, then first char is incremented //
	////////////////////////////////////////////////////

	int digit = ' ';
	const int linewidth = listingLineNumberWidth;
	uint32_t currentLine = sourcePosStack.at(IncludeLevel).line;
	aint linenumber = currentLine % 10000;
	if (5 == linewidth) {		// five-digit number, calculate the leading "digit"
		digit = currentLine / 10000 + '0';
		if (digit > '~') digit = '~';
		if (currentLine >= 10000) linenumber += 10000;
	}
	memset(buffer, ' ', 24);
	if (markReplay) buffer[23] = '>';
	if (Options::LST_T_MC_ONLY == Options::syx.ListingType) buffer[23] = '{';
	SPRINTF2(buffer, LINEMAX, "%*u", linewidth, linenumber); buffer[linewidth] = ' ';
	memcpy(buffer + linewidth, "++++++", IncludeLevel > 6 - linewidth ? 6 - linewidth : IncludeLevel);
	SPRINTF1(buffer + 6, LINEMAX, "%04X", hexadd & 0xFFFF); buffer[10] = ' ';
	if (digit > '0') *buffer = digit & 0xFF;
	// if substitutedLine is completely empty, list rather source line any way
	if (!*substitutedLine) substitutedLine = line;
	STRCPY(buffer + 24, LINEMAX2-24, substitutedLine);
	// add EOL comment if substituted was used and EOL comment is available
	if (substitutedLine != line && eolComment) STRCAT(buffer, LINEMAX2, eolComment);
}

static void ListFileStringRtrim() {
	// find end of currently prepared line
	char* beyondLine = pline+24;
	while (*beyondLine) ++beyondLine;
	// and remove trailing white space (space, tab, newline, carriage return, etc..)
	while (pline < beyondLine && White(beyondLine[-1])) --beyondLine;
	// set new line and new string terminator after
	*beyondLine++ = '\n';
	*beyondLine = 0;
}

// returns FILE* handle to either actual file defined by --lst=xxx, or stderr if --msg=lst, or NULL
// ! do not fclose this handle, for fclose logic use the FP_ListingFile variable itself !
FILE* GetListingFile() {
	if (NULL != FP_ListingFile) return FP_ListingFile;
	if (OV_LST == Options::OutputVerbosity) return stderr;
	return NULL;
}

void ListFile(bool showAsSkipped) {
	auto& currentPass = CurrentPass();
	if (LASTPASS != pass || NULL == GetListingFile() || currentPass.skipNextListing || Options::syx.IsListingSuspended) {
		currentPass.skipNextListing = false;
		nListBytes = 0;
		return;
	}
	if (showAsSkipped && Options::LST_T_ACTIVE == Options::syx.ListingType) {
		assert(nListBytes <= 0);	// inactive line should not produce any machine code?!
		nListBytes = 0;
		return;		// filter out all "inactive" lines
	}
	if (Options::LST_T_MC_ONLY == Options::syx.ListingType && nListBytes <= 0) {
		return;		// filter out all lines without machine-code bytes
	}
	int pos = 0;
	do {
		if (showAsSkipped) substitutedLine = line;	// override substituted lines in skipped mode
		PrepareListLine(pline, currentPass.listAddress, 0 != currentPass.replayDepth);
		const bool hideSource = !showAsSkipped && (currentPass.lastListedLine == CompiledCurrentLine);
		if (hideSource) pline[24] = 0;				// hide *same* source line on sub-sequent list-lines
		currentPass.lastListedLine = CompiledCurrentLine;	// remember this line as listed
		char* pp = pline + 10;
		int BtoList = (nListBytes < 4) ? nListBytes : 4;
		for (int i = 0; i < BtoList; ++i) {
			if (-2 == ListEmittedBytes[i + pos]) pp += (memcpy(pp, "...", 3), 3);
			else pp += SPRINTF1(pp, 4, " %02X", ListEmittedBytes[i + pos]);
		}
		*pp = ' ';
		if (showAsSkipped) pline[11] = '~';
		ListFileStringRtrim();
		fputs(pline, GetListingFile());
		nListBytes -= BtoList;
		currentPass.listAddress += BtoList;
		pos += BtoList;
	} while (0 < nListBytes);
	nListBytes = 0;
	currentPass.listAddress = CurrentPass().CurAddress;	// move beyond unlisted but emitted bytes
}

void ListSilentOrExternalEmits() {
	// catch silent/external emits like "sj.add_byte(0x123)" from Lua script
	if (0 == nListBytes) return;		// no silent/external emit happened
	++CompiledCurrentLine;
	char silentOrExternalBytes[] = "; these bytes were emitted silently/externally (lua script?)";
	substitutedLine = silentOrExternalBytes;
	eolComment = nullptr;
	ListFile();
	substitutedLine = line;
}

static bool someByteEmitted = false;

bool DidEmitByte() {	// returns true if some byte was emitted since last call to this function
	bool didEmit = someByteEmitted;		// value to return
	someByteEmitted = false;			// reset the flag
	return didEmit;
}

bool DidWriteOutputByte() {		// returns true while output/raw/tapout is active and some byte was emitted to it
	aint expectedDestLen = WBLength + destlen;
	return ((FP_Output || FP_RAW || FP_tapout) && expectedDestLen);
}

static void EmitByteNoListing(int byte, bool preserveDeviceMemory = false) {
	someByteEmitted = true;
	if (LASTPASS == pass) {
		WriteBuffer[WBLength++] = (char)byte;
		if (DESTBUFLEN == WBLength) WriteDest();
		// Intel HEX has own buffering scheme and needs fresh CurAddress, so it's outside of WriteDest()
		if (nullptr != FP_HEX) EmitToHex(static_cast<uint8_t>(byte));
	}
	// the page-checking in device mode must be done in all passes, the slot can have "wrap" option
	if (DeviceID) {
		Device->CheckPage(CDevice::CHECK_EMIT);
		if (MemoryPointer) {
			if (LASTPASS == pass && !preserveDeviceMemory) *MemoryPointer = (char)byte;
			++MemoryPointer;
		}
	} else {
		CheckRamLimitExceeded();
	}
	++CurrentPass().CurAddress;
	if (DISP_NONE != CurrentPass().dispMode) ++CurrentPass().dispAddress;
}

static bool PageDiffersWarningShown = false;

void EmitByte(int byte, bool isInstructionStart) {
	if (isInstructionStart) {
		// SLD (Source Level Debugging) tracing-data logging
		if (IsSldExportActive()) {
			page_t pageNum = Page->Number;
			if (DISP_NONE != CurrentPass().dispMode) {
				page_t mappingPageNum = Device->GetPageOfA16(CurrentPass().CurAddress);
				if (LABEL_PAGE_UNDEFINED == CurrentPass().dispPageNum) {	// special DISP page is not set, use mapped
					pageNum = mappingPageNum;
				} else {
					pageNum = CurrentPass().dispPageNum;					// special DISP page is set, use it instead
					if (pageNum != mappingPageNum && !PageDiffersWarningShown) {
						WarningById(W_DISP_MEM_PAGE);
						PageDiffersWarningShown = true;		// show warning about different mapping only once
					}
				}
			}
			WriteToSldFile(pageNum, CurrentPass().CurAddress);
		}
	}
	byte &= 0xFF;
	if (nListBytes < LIST_EMIT_BYTES_BUFFER_SIZE-1) {
		ListEmittedBytes[nListBytes++] = byte;		// write also into listing
	} else {
		if (nListBytes < LIST_EMIT_BYTES_BUFFER_SIZE) {
			// too many bytes, show it in listing as "..."
			ListEmittedBytes[nListBytes++] = -2;
		}
	}
	EmitByteNoListing(byte);
}

void EmitWord(int word, bool isInstructionStart) {
	EmitByte(word & 0xFF, isInstructionStart);
	EmitByte((word >> 8) & 0xFF, false);			// don't use "/ 256", doesn't work as expected for negative values!
}

void EmitBytes(const int* bytes, bool isInstructionStart) {
	if (BYTES_END_MARKER == *bytes) {
		Error("Illegal instruction", line, IF_FIRST);
		SkipToEol(lp);
	}
	while (BYTES_END_MARKER != *bytes) {
		EmitByte(*bytes++, isInstructionStart);
		isInstructionStart = (INSTRUCTION_START_MARKER == *bytes);	// only true for first byte, or when marker
		if (isInstructionStart) ++bytes;
	}
}

void EmitWords(const int* words, bool isInstructionStart) {
	while (BYTES_END_MARKER != *words) {
		EmitWord(*words++, isInstructionStart);
		isInstructionStart = false;		// only true for first word
	}
}

void EmitBlock(aint byte, aint len, bool preserveDeviceMemory, int emitMaxToListing) {
	if (len <= 0) {
		CurrentPass().CurAddress += len;
		if (DISP_NONE != CurrentPass().dispMode) CurrentPass().dispAddress += len;
		if (DeviceID)	Device->CheckPage(CDevice::CHECK_NO_EMIT);
		else			CheckRamLimitExceeded();
		return;
	}
	if (LIST_EMIT_BYTES_BUFFER_SIZE <= nListBytes + emitMaxToListing) {	// clamp emit to list buffer
		emitMaxToListing = LIST_EMIT_BYTES_BUFFER_SIZE - nListBytes;
	}
	while (len--) {
		int dVal = (preserveDeviceMemory && DeviceID && MemoryPointer) ? MemoryPointer[0] : byte;
		EmitByteNoListing(byte, preserveDeviceMemory);
		if (LASTPASS == pass && emitMaxToListing) {
			// put "..." marker into listing if some more bytes are emitted after last listed
			if ((0 == --emitMaxToListing) && len) ListEmittedBytes[nListBytes++] = -2;
			else ListEmittedBytes[nListBytes++] = dVal&0xFF;
		}
	}
}

// if offset is negative, it functions as "how many bytes from end of file"
// if length is negative, it functions as "how many bytes from end of file to not load"
void BinIncFile(fullpath_ref_t file, aint offset, aint length) {
	// open the desired file
	FILE* bif;
	if (!FOPEN_ISOK(bif, file.full, "rb")) Error("opening file", file.str.c_str());

	// Get length of file
	int totlen = 0, advanceLength;
	if (bif && (fseek(bif, 0, SEEK_END) || (totlen = ftell(bif)) < 0)) Error("telling file length", file.str.c_str(), FATAL);

	// process arguments (extra features like negative offset/length or INT_MAX length)
	// negative offset means "from the end of file"
	if (offset < 0) offset += totlen;
	// negative length means "except that many from end of file"
	if (length < 0) length += totlen - offset;
	// default length INT_MAX is "till the end of file"
	if (INT_MAX == length) length = totlen - offset;
	// verbose output of final values (before validation may terminate assembler)
	if (LASTPASS == pass && Options::OutputVerbosity <= OV_ALL) {
		char diagnosticTxt[MAX_PATH];
		SPRINTF4(diagnosticTxt, MAX_PATH, "include data: name=%s (%d bytes) Offset=%d  Len=%d", file.str.c_str(), totlen, offset, length);
		_CERR diagnosticTxt _ENDL;
	}
	// validate the resulting [offset, length]
	if (offset < 0 || length < 0 || totlen < offset + length) {
		Error("file too short", file.str.c_str());
		offset = std::clamp(offset, 0, totlen);
		length = std::clamp(length, 0, totlen - offset);
		assert((0 <= offset) && (offset + length <= totlen));
	}
	if (0 == length) {
		Warning("include data: requested to include no data (length=0)");
		if (bif) fclose(bif);
		return;
	}
	assert(nullptr != bif);				// otherwise it was handled by 0 == length case above

	if (pass != LASTPASS) {
		while (length) {
			advanceLength = length;		// maximum possible to advance in address space
			if (DeviceID) {				// particular device may adjust that to less
				const int32_t remaining = Device->CheckPage(CDevice::CHECK_EMIT);
				// if there's no more remaining device memory, advance by rest of the length, otherwise chunk it
				if (remaining) advanceLength = std::min(length, remaining);
			}
			length -= advanceLength;
			if (length <= 0 && 0 == advanceLength) Error("BinIncFile internal error", NULL, FATAL);
			CurrentPass().CurAddress += advanceLength;
			if (DISP_NONE != CurrentPass().dispMode) CurrentPass().dispAddress += advanceLength;
		}
	} else {
		// Seek to the beginning of part to include
		if (fseek(bif, offset, SEEK_SET) || ftell(bif) != offset) {
			Error("seeking in file to offset", file.str.c_str(), FATAL);
		}

		// Reading data from file
		char* data = new char[length + 1], * bp = data;
		if (NULL == data) ErrorOOM();
		size_t res = fread(bp, 1, length, bif);
		if (res != (size_t)length) Error("reading data from file failed", file.str.c_str(), FATAL);
		while (length--) EmitByteNoListing(*bp++);
		delete[] data;
	}
	fclose(bif);
}

static void OpenDefaultList(fullpath_ref_t inputFile);

static stdin_log_t::const_iterator stdin_read_it;
static stdin_log_t* stdin_log = nullptr;

void OpenFile(fullpath_ref_t nfilename, stdin_log_t* fStdinLog)
{
	if (++IncludeLevel > 20) {
		Error("Over 20 files nested", NULL, ALL);
		--IncludeLevel;
		return;
	}
	assert(!fStdinLog || nfilename.full.empty());
	if (fStdinLog) {
		FP_Input = stdin;
		stdin_log = fStdinLog;
		stdin_read_it = stdin_log->cbegin();	// reset read iterator (for 2nd+ pass)
	} else {
		if (!FOPEN_ISOK(FP_Input, nfilename.full, "rb")) {
			Error("opening file", nfilename.str.c_str(), ALL);
			--IncludeLevel;
			return;
		}
	}

	CurrentPass().sourceBlockLevel += 2;
	fullpath_p_t oFileNameFull = fileNameFull;

	// archive the filename (for referencing it in SLD tracing data or listing/errors)
	fileNameFull = &nfilename;
	sourcePosStack.emplace_back(nfilename.str.c_str());

	// refresh pre-defined values related to file/include
	DefineTable.Replace("__INCLUDE_LEVEL__", IncludeLevel);
	DefineTable.Replace("__FILE__", nfilename.str.c_str());
	if (0 == IncludeLevel) DefineTable.Replace("__BASE_FILE__", nfilename.str.c_str());

	// open default listing file for each new source file (if default listing is ON) / explicit listing is already opened
	if (0 == IncludeLevel && Options::IsDefaultListingName) OpenDefaultList(nfilename);
	// show in listing file which file was opened
	FILE* listFile = GetListingFile();
	if (LASTPASS == pass && listFile) {
		fputs("# file opened: ", listFile);
		fputs(nfilename.str.c_str(), listFile);
		fputs("\n", listFile);
	}

	rlpbuf = rlpbuf_end = rlbuf;
	colonSubline = false;
	blockComment = 0;
	const auto& sldSwapSrcPos = CurrentPass().sldSwapSrcPos;
	const aint osldSwapSrcPos = sldSwapSrcPos;

	ReadBufLine();

	LabelTable.SizeBoundary(CLabelTable::BOUNDARY_MAIN);
	CurrentPass().sourceBlockLevel -= 2;

	if (stdin != FP_Input) fclose(FP_Input);
	else {
		if (1 == pass) {
			stdin_log->push_back(0);	// add extra zero terminator
			clearerr(stdin);			// reset EOF on the stdin for another round of input
		}
	}

	if (osldSwapSrcPos != sldSwapSrcPos && IncludeLevel) WarningById(W_SLD_SWAP, nfilename.str.c_str());
	// show in listing file which file was closed
	if (LASTPASS == pass && listFile) {
		fputs("# file closed: ", listFile);
		fputs(nfilename.str.c_str(), listFile);
		fputs("\n", listFile);

		// close listing file (if "default" listing filename is used)
		if (FP_ListingFile && 0 == IncludeLevel && Options::IsDefaultListingName) {
			if (Options::AddLabelListing) LabelTable.Dump();
			fclose(FP_ListingFile);
			FP_ListingFile = NULL;
		}
	}

	--IncludeLevel;

	CurrentPass().maxSourceLine = std::max(CurrentPass().maxSourceLine, sourcePosStack.back().line);
	sourcePosStack.pop_back();
	fileNameFull = oFileNameFull;

	// refresh pre-defined values related to file/include
	DefineTable.Replace("__INCLUDE_LEVEL__", IncludeLevel);
	DefineTable.Replace("__FILE__", fileNameFull ? fileNameFull->str.c_str() : "<none>");
	if (-1 == IncludeLevel) DefineTable.Replace("__BASE_FILE__", "<none>");
}

void IncludeFile(fullpath_ref_t nfilename)
{
	auto oStdin_log = stdin_log;
	auto oStdin_read_it = stdin_read_it;
	FILE* oFP_Input = FP_Input;
	FP_Input = 0;

	char* pbuf = rlpbuf, * pbuf_end = rlpbuf_end, * buf = STRDUP(rlbuf);
	if (buf == NULL) ErrorOOM();
	bool oColonSubline = colonSubline;
	if (blockComment) Error("Internal error 'block comment'", NULL, FATAL);	// comment can't INCLUDE

	OpenFile(nfilename);

	colonSubline = oColonSubline;
	rlpbuf = pbuf, rlpbuf_end = pbuf_end;
	STRCPY(rlbuf, 8192, buf);
	free(buf);

	FP_Input = oFP_Input;
	stdin_log = oStdin_log;
	stdin_read_it = oStdin_read_it;
}

typedef struct {
	char	name[12];
	size_t	length;
	byte	marker[16];
} BOMmarkerDef;

const BOMmarkerDef UtfBomMarkers[] = {
	{ { "UTF8" }, 3, { 0xEF, 0xBB, 0xBF } },
	{ { "UTF32BE" }, 4, { 0, 0, 0xFE, 0xFF } },
	{ { "UTF32LE" }, 4, { 0xFF, 0xFE, 0, 0 } },		// must be detected *BEFORE* UTF16LE
	{ { "UTF16BE" }, 2, { 0xFE, 0xFF } },
	{ { "UTF16LE" }, 2, { 0xFF, 0xFE } }
};

static bool ReadBufData() {
	// check here also if `line` buffer is not full
	if ((LINEMAX-2) <= (rlppos - line)) Error("Line too long", NULL, FATAL);
	// now check for read data
	if (rlpbuf < rlpbuf_end) return 1;		// some data still in buffer
	// check EOF on files in every pass, stdin only in first, following will starve the stdin_log
	if ((stdin != FP_Input || 1 == pass) && feof(FP_Input)) return 0;	// no more data in file
	// read next block of data
	rlpbuf = rlbuf;
	// handle STDIN file differently (pass1 = read it, pass2+ replay "log" variable)
	if (1 == pass || stdin != FP_Input) {	// ordinary file is re-read every pass normally
		rlpbuf_end = rlbuf + fread(rlbuf, 1, 4096, FP_Input);
		*rlpbuf_end = 0;					// add zero terminator after new block
	}
	if (stdin == FP_Input) {
		// store copy of stdin into stdin_log during pass 1
		if (1 == pass && rlpbuf < rlpbuf_end) {
			stdin_log->insert(stdin_log->end(), rlpbuf, rlpbuf_end);
		}
		// replay the log in 2nd+ pass
		if (1 < pass) {
			rlpbuf_end = rlpbuf;
			long toCopy = std::min(8000L, (long)std::distance(stdin_read_it, stdin_log->cend()));
			if (0 < toCopy) {
				memcpy(rlbuf, &(*stdin_read_it), toCopy);
				stdin_read_it += toCopy;
				rlpbuf_end += toCopy;
			}
			*rlpbuf_end = 0;				// add zero terminator after new block
		}
	}
	// check UTF BOM markers only at the beginning of the file (source line == 0)
	assert(!sourcePosStack.empty());
	if (sourcePosStack.back().line) {
		return (rlpbuf < rlpbuf_end);		// return true if some data were read
	}
	//UTF BOM markers detector
	for (const auto & bomMarkerData : UtfBomMarkers) {
		if (rlpbuf_end < (rlpbuf + bomMarkerData.length)) continue;	// not enough bytes in buffer
		if (memcmp(rlpbuf, bomMarkerData.marker, bomMarkerData.length)) continue;	// marker not found
		if (&bomMarkerData != UtfBomMarkers) {	// UTF8 is first in the array, other markers show error
			Error("Invalid UTF encoding detected (only ASCII and UTF8 works)", bomMarkerData.name, FATAL);
		}
		rlpbuf += bomMarkerData.length;	// skip the UTF8 BOM marker
	}
	return (rlpbuf < rlpbuf_end);			// return true if some data were read
}

void ReadBufLine(bool Parse, bool SplitByColon) {
	// if everything else fails (no data, not running, etc), return empty line
	*line = 0;
	// try to read through the buffer and produce new line from it
	while (CurrentPass().sourceActive && ReadBufData()) {
		// start of new line (or fake "line" by colon)
		bool IsLabel = true, sizeofTag = false;
		aint indentedColumns = 0;
		rlppos = line;
		substitutedLine = line;		// also reset "substituted" line to the raw new one
		eolComment = NULL;
		if (colonSubline) {			// starting from colon (creating new fake "line")
			colonSubline = false;	// (can't happen inside block comment)
			*(rlppos++) = ' ';
			IsLabel = false;
			// check for SIZEOF boundary tags `::` and `:.:`, insert them as separate line
			if ('.' == *rlpbuf) *rlppos++ = *rlpbuf++;	// copy dot char in any case (whether it's part of `:.:` or of something else
			if (ReadBufData() && (':' == *rlpbuf)) {	// SIZEOF tag detected, recreate the tag line as result
				line[0] = ':';
				*rlppos++ = *rlpbuf++;
				sizeofTag = true;						// and finish this line ASAP (eating EOL if possible)
			}
		} else {					// starting real new line
			IsLabel = (0 == blockComment);
			if (IsLabel && SplitByColon) {	// line can have label and may be processed by ReadBufLine (like split by colons)
				// skip indented '>' as if it was not part of source (only space and tab can be used)
				while (ReadBufData() && ((' ' == *rlpbuf) || ('\t' == *rlpbuf))) *rlppos++ = *rlpbuf++;
				if (ReadBufData() && ('>' == *rlpbuf)) {	// label indentation feature, discard all till here
					indentedColumns = 1 + rlppos - line;	// track how many columns were discarded
					++rlpbuf;			// advance after the indentation greater-than >
					rlppos = line;		// discard copied whitespace
				} else {				// whitespace as part of line, preserve copied whitespace
					IsLabel &= (line == rlppos);	// label not possible if whitespace was copied
				}
			}
		}
		bool afterNonAlphaNum, afterNonAlphaNumNext = true;
		// copy data from read buffer into `line` buffer until EOL/colon is found
		while (
				!sizeofTag && ReadBufData() && '\n' != *rlpbuf && '\r' != *rlpbuf &&	// split by EOL
				// split by colon only on 2nd+ char && SplitByColon && not inside block comment
				(blockComment || !SplitByColon || rlppos == line || ':' != *rlpbuf)) {
			// copy the new character to new line
			*rlppos = *rlpbuf++;
			afterNonAlphaNum = afterNonAlphaNumNext;
			afterNonAlphaNumNext = !isalnum((byte)*rlppos);
			// handle EOL escaping, limited implementation, usage not recommended
			if ('\\' == *rlppos && ReadBufData() && ('\r' == *rlpbuf || '\n' == *rlpbuf))  {
				char CRLFtest = (*rlpbuf++) ^ ('\r'^'\n');	// flip CR->LF || LF->CR (and eats first)
				if (ReadBufData() && CRLFtest == *rlpbuf) ++rlpbuf;	// if CRLF/LFCR pair, eat also second
				sourcePosStack.back().nextSegment();	// mark last line in errors/etc
				continue;								// continue with chars from next line
			}
			// Block comments logic first (anything serious may happen only "outside" of block comment
			if ('*' == *rlppos && ReadBufData() && '/' == *rlpbuf) {
				if (0 < blockComment) --blockComment;	// block comment ends here, -1 from nesting
				++rlppos;	*rlppos++ = *rlpbuf++;		// copy the second char too
				continue;
			}
			if ('/' == *rlppos && ReadBufData() && '*' == *rlpbuf) {
				++rlppos, ++blockComment;				// block comment starts here, nest +1 more
				*rlppos++ = *rlpbuf++;					// copy the second char too
				continue;
			}
			if (blockComment) {							// inside block comment just copy chars
				++rlppos;
				continue;
			}
			// check if still in label area, if yes, copy the finishing colon as char (don't split by it)
			if ((IsLabel = (IsLabel && islabchar(*rlppos)))) {
				++rlppos;					// label character
				//SMC offset handling
				if (ReadBufData() && '+' == *rlpbuf) {	// '+' after label, add it as SMC_offset syntax
					IsLabel = false;
					*rlppos++ = *rlpbuf++;
					if (ReadBufData() && (isdigit(byte(*rlpbuf)) || '*' == *rlpbuf)) *rlppos++ = *rlpbuf++;
				}
				if (ReadBufData() && ':' == *rlpbuf) {	// colon after label, add it
					*rlppos++ = *rlpbuf++;
					IsLabel = false;
				}
				continue;
			}
			// not in label any more, check for EOL comments ";" or "//"
			if ((';' == *rlppos) || ('/' == *rlppos && ReadBufData() && '/' == *rlpbuf)) {
				eolComment = rlppos;
				++rlppos;					// EOL comment ";"
				while (ReadBufData() && '\n' != *rlpbuf && '\r' != *rlpbuf) *rlppos++ = *rlpbuf++;
				continue;
			}
			// check for string literals - double/single quotes
			if (afterNonAlphaNum && ('"' == *rlppos || '\'' == *rlppos)) {
				const bool quotes = '"' == *rlppos;
				int escaped = 0;
				do {
					if (escaped) --escaped;
					++rlppos;				// previous char confirmed
					*rlppos = ReadBufData() ? *rlpbuf : 0;	// copy next char (if available)
					if (!*rlppos || '\r' == *rlppos || '\n' == *rlppos) *rlppos = 0;	// not valid
					else ++rlpbuf;			// buffer char read (accepted)
					if (quotes && !escaped && '\\' == *rlppos) escaped = 2;	// escape sequence detected
				} while (*rlppos && (escaped || (quotes ? '"' : '\'') != *rlppos));
				if (*rlppos) ++rlppos;		// there should be ending "/' in line buffer, confirm it
				continue;
			}
			// anything else just copy
			++rlppos;				// previous char confirmed
		} // while "some char in buffer, and it's not line delimiter"
		// line interrupted somehow, may be correctly finished, check + finalize line and process it
		*rlppos = 0;
		// skip <EOL> char sequence in read buffer
		if (ReadBufData() && ('\r' == *rlpbuf || '\n' == *rlpbuf)) {
			char CRLFtest = (*rlpbuf++) ^ ('\r'^'\n');	// flip CR->LF || LF->CR (and eats first)
			if (ReadBufData() && CRLFtest == *rlpbuf) ++rlpbuf;	// if CRLF/LFCR pair, eat also second
			// if this was very last <EOL> in file (on non-empty line), add one more fake empty line
			if (!ReadBufData() && *line) *rlpbuf_end++ = '\n';	// to make listing files "as before"
		} else {
			// advance over single colon if that was the reason to terminate line parsing
			// (if there was sizeof tag, the colon was already processed as part of tag, but works also as split-colon!)
			colonSubline = sizeofTag || (SplitByColon && ReadBufData() && (':' == *rlpbuf) && ++rlpbuf);
			// I can't look here two chars ahead to see if it's `:.:` to just append it to end of empty line
			// so any of the SIZEOF boundaries will go to separate line (also can't be at beginning of line in source)
		}
		// do +1 for very first colon-segment only (rest is +1 due to artificial space at beginning)
		// remove +1 for SIZEOF tags which don't have extra space
		assert(!sourcePosStack.empty());
		size_t advanceColumns = colonSubline ? (0 == sourcePosStack.back().colEnd) + (rlppos - line - sizeofTag) + indentedColumns : 0;
		sourcePosStack.back().nextSegment(colonSubline, advanceColumns);
		// line is parsed and ready to be processed
		if (Parse) 	ParseLine();	// processed here in loop
		else 		return;			// processed externally
	} // while (CurrentPass().sourceActive && ReadBufData())
}

static void OpenListImp(const fs::path & listFilename) {
	// if STDERR is configured to contain listing, disable other listing files
	if (OV_LST == Options::OutputVerbosity) return;
	if (listFilename.empty()) return;
	// in first pass overwrite the file, in later passes append to it
	if (!FOPEN_ISOK(FP_ListingFile, listFilename, pass <= 1 ? "w" : "a")) {
		Error("opening file for write", listFilename.u8string().c_str(), FATAL);
	}
}

void OpenList() {
	// if STDERR is configured to contain listing, disable other listing files
	if (OV_LST == Options::OutputVerbosity) return;
	// check if listing file is already opened, or it is set to "default" file names
	if (Options::IsDefaultListingName || NULL != FP_ListingFile) return;
	// Only explicit listing files are opened here
	OpenListImp(Options::ListingFName);
}

static void OpenDefaultList(fullpath_ref_t inputFile) {
	// if STDERR is configured to contain listing, disable other listing files
	if (OV_LST == Options::OutputVerbosity) return;
	// check if listing file is already opened, or it is set to explicit file name
	if (!Options::IsDefaultListingName || NULL != FP_ListingFile) return;
	if (inputFile.full.empty()) return;		// no filename provided
	// Create default listing name, and try to open it
	fs::path listName { inputFile.full };
	listName.replace_extension("lst");
	OpenListImp(listName);
}

void SetDestinationSize(aint requestedSize) {
	if (-1 == destinationSize) destinationSize = requestedSize;
	else if (destinationSize != requestedSize) ErrorInt("[SIZE] Different size than previous", destinationSize);
}

void CloseDest() {
	// Flush buffer before any other operations
	WriteDest();
	// does main output file exist? (to close it)
	if (FP_Output == NULL) return;
	// pad to desired size (and check for exceed of it)
	if (destinationSize != -1) {
		if (destlen > destinationSize) {
			ErrorInt("File exceeds 'size' by", destlen - destinationSize);
		}
		memset(WriteBuffer, 0, DESTBUFLEN);
		while (destlen < destinationSize) {
			WBLength = std::min(aint(DESTBUFLEN), destinationSize-destlen);
			WriteDest();
		}
		destinationSize = -1;
	}
	fclose(FP_Output);
	FP_Output = NULL;
	destlen = 0;
}

void SeekDest(long offset, int method) {
	WriteDest();
	if (FP_Output != NULL && fseek(FP_Output, offset, method)) {
		Error("File seek error (FPOS)", NULL, FATAL);
	}
}

void NewDest(const fs::path & newfilename, int mode) {
	// close previous output file
	CloseDest();

	// and open new file (keep previous/default name, if no explicit was provided)
	if (!newfilename.empty()) Options::DestinationFName = newfilename;
	OpenDest(mode);
}

void OpenDest(int mode) {
	destlen = 0;
	if (mode != OUTPUT_TRUNCATE && !FileExists(Options::DestinationFName)) {
		mode = OUTPUT_TRUNCATE;
	}
	if (!Options::NoDestinationFile) {
		if (!FOPEN_ISOK(FP_Output, Options::DestinationFName, mode == OUTPUT_TRUNCATE ? "wb" : "r+b")) {
			Error("opening file for write", Options::DestinationFName.u8string().c_str(), FATAL);
		} else if (OUTPUT_TRUNCATE == mode) {
			AddDeleteOnError(Options::DestinationFName);	// cleanonerror only in truncate (create) mode
		}
	}
	Options::NoDestinationFile = false;
	if (NULL == FP_RAW && "-" == Options::RAWFName) {
		FP_RAW = stdout;
		fflush(stdout);
		switchStdOutIntoBinaryMode();
	}
	if (FP_RAW == NULL && Options::RAWFName.has_filename()) {
		if (FOPEN_ISOK(FP_RAW, Options::RAWFName, "wb")) AddDeleteOnError(Options::RAWFName);
		else Error("opening file for write", Options::RAWFName.u8string().c_str());
	}
	if (FP_Output != NULL && mode != OUTPUT_TRUNCATE) {
		if (fseek(FP_Output, 0, mode == OUTPUT_REWIND ? SEEK_SET : SEEK_END)) {
			Error("File seek error (OUTPUT)", NULL, FATAL);
		}
	}
}

void CloseTapFile()
{
	char tap_data[2];

	WriteDest();
	if (FP_tapout == NULL) return;

	tap_data[0] = tape_parity & 0xFF;
	if (fwrite(tap_data, 1, 1, FP_tapout) != 1) Error("Write error (disk full?)", NULL, FATAL);

	if (fseek(FP_tapout, tape_seek, SEEK_SET)) Error("File seek end error in TAPOUT", NULL, FATAL);

	tap_data[0] =  tape_length     & 0xFF;
	tap_data[1] = (tape_length>>8) & 0xFF;
	if (fwrite(tap_data, 1, 2, FP_tapout) != 2) Error("Write error (disk full?)", NULL, FATAL);

	fclose(FP_tapout);
	FP_tapout = NULL;
	destlen = 0;
}

void OpenTapFile(const fs::path & tapename, int flagbyte)
{
	CloseTapFile();

	if (!FOPEN_ISOK(FP_tapout,tapename, "r+b")) {
		Error( "opening file for write", tapename.u8string().c_str());
		return;
	}
	// not adding to --cleanonerror, because this is appending to some file, not creating it
	if (fseek(FP_tapout, 0, SEEK_END)) Error("File seek end error in TAPOUT", tapename.u8string().c_str(), FATAL);

	tape_seek = ftell(FP_tapout);
	tape_parity = flagbyte;
	tape_length = 2;

	byte tap_data[3] = { 0, 0, (byte)flagbyte };

	if (sizeof(tap_data) != fwrite(tap_data, 1, sizeof(tap_data), FP_tapout)) {
		fclose(FP_tapout);
		Error("Write error (disk full?)", NULL, FATAL);
	}
	destlen = 0;
}

// check if file exists and can be read for content
bool FileExists(const fs::path & file_name) {
	return	fs::exists(file_name) && (
		fs::is_regular_file(file_name) ||
		fs::is_character_file(file_name)	// true for very rare files like /dev/null
	);
}

bool FileExistsCstr(const char* file_name) {
	if (nullptr == file_name) return false;
	return FileExists(fs::u8path(file_name));
}

void Close() {
	CloseDest();
	CloseTapFile();
	if (FP_ExportFile != NULL) {
		fclose(FP_ExportFile);
		FP_ExportFile = NULL;
	}
	CloseHex();
	if (FP_RAW != NULL) {
		if (stdout != FP_RAW) fclose(FP_RAW);
		FP_RAW = NULL;
	}
	if (FP_ListingFile != NULL) {
		fclose(FP_ListingFile);
		FP_ListingFile = NULL;
	}
	CloseSld();
	CloseBreakpointsFile();
}

// negative start means from end of RAM, zero or negative length means from end of RAM
int SaveRAM(FILE* ff, int start, int length) {
	aint save = 0;
	if (!DeviceID || start < -0x1'0000 || 0xFFFF < start) return 0;
	if (start < 0) start += 0x1'0000;							// count from end of RAM
	if (length <= 0) length += 0x1'0000 - start;				// count from end of RAM (can NOT be zero)
	if (length <= 0) return 0;									// start was after the requested end
	if (0x1'0000 < start + length) length = 0x1'0000 - start;	// clamp length to RAM size
	assert(0 <= start && start < 0x1'0000 && 0 < length && start + length <= 0x1'0000);

	CDeviceSlot* S;
	for (int i=0;i<Device->SlotsCount;i++) {
		S = Device->GetSlot(i);
		if (start >= (int)S->Address  && start < (int)(S->Address + S->Size)) {
			if (length < (int)(S->Size - (start - S->Address))) {
				save = length;
			} else {
				save = S->Size - (start - S->Address);
			}
			if ((aint) fwrite(S->Page->RAM + (start - S->Address), 1, save, ff) != save) {
				return 0;
			}
			length -= save;
			start += save;
			if (length <= 0) {
				return 1;
			}
		}
	}
	return 0;		// unreachable (with current devices)
}

unsigned int MemGetWord(unsigned int address) {
	return MemGetByte(address) + (MemGetByte(address+1)<<8);
}

unsigned char MemGetByte(unsigned int address) {
	if (!DeviceID || pass != LASTPASS) {
		return 0;
	}

	CDeviceSlot* S;
	for (int i=0;i<Device->SlotsCount;i++) {
		S = Device->GetSlot(i);
		if (address >= (unsigned int)S->Address  && address < (unsigned int)S->Address + (unsigned int)S->Size) {
			return S->Page->RAM[address - S->Address];
		}
	}

	ErrorInt("MemGetByte: Error reading address", address);
	return 0;
}


int SaveBinary(const fs::path & fname, aint start, aint length) {
	FILE* ff;
	if (!FOPEN_ISOK(ff, fname, "wb")) Error("opening file for write", fname.u8string().c_str(), FATAL);
	AddDeleteOnError(fname);
	int result = SaveRAM(ff, start, length);
	fclose(ff);
	return result;
}


int SaveBinary3dos(const fs::path & fname, aint start, aint length, byte type, word w2, word w3) {
	FILE* ff;
	if (!FOPEN_ISOK(ff, fname, "wb")) Error("opening file for write", fname.u8string().c_str(), FATAL);
	AddDeleteOnError(fname);
	// prepare +3DOS 128 byte header content
	constexpr aint hsize = 128;
	const aint full_length = hsize + length;
	byte sum = 0, p3dos_header[hsize] { "PLUS3DOS\032\001" };
	p3dos_header[11] = byte(full_length>>0);
	p3dos_header[12] = byte(full_length>>8);
	p3dos_header[13] = byte(full_length>>16);
	p3dos_header[14] = byte(full_length>>24);
	// +3 BASIC 8 byte header filled with "relevant values"
	p3dos_header[15+0] = type;
	p3dos_header[15+1] = byte(length>>0);
	p3dos_header[15+2] = byte(length>>8);
	p3dos_header[15+3] = byte(w2>>0);
	p3dos_header[15+4] = byte(w2>>8);
	p3dos_header[15+5] = byte(w3>>0);
	p3dos_header[15+6] = byte(w3>>8);
	// calculat checksum of the header
	for (const byte v : p3dos_header) sum += v;
	p3dos_header[hsize-1] = sum;
	// write header and data
	int result = (hsize == (aint) fwrite(p3dos_header, 1, hsize, ff)) ? SaveRAM(ff, start, length) : 0;
	fclose(ff);
	return result;
}


int SaveBinaryAmsdos(const fs::path & fname, aint start, aint length, word start_adr, byte type) {
	FILE* ff;
	if (!FOPEN_ISOK(ff, fname, "wb")) {
		Error("opening file for write", fname.u8string().c_str(), SUPPRESS);
		return 0;
	}
	AddDeleteOnError(fname);
	// prepare AMSDOS 128 byte header content
	constexpr aint hsize = 128;
	byte amsdos_header[hsize] {};	// all zeroed (user_number and filename stay like that, just zeroes)
	amsdos_header[0x12] = type;
	amsdos_header[0x15] = byte(start>>0);
	amsdos_header[0x16] = byte(start>>8);
	amsdos_header[0x18] = amsdos_header[0x40] = byte(length>>0);
	amsdos_header[0x19] = amsdos_header[0x41] = byte(length>>8);
	amsdos_header[0x1A] = byte(start_adr>>0);
	amsdos_header[0x1B] = byte(start_adr>>8);
	// calculat checksum of the header
	word sum = 0;
	for (int ii = 0x43; ii--; ) sum += amsdos_header[ii];
	amsdos_header[0x43] = byte(sum>>0);
	amsdos_header[0x44] = byte(sum>>8);
	// write header and data
	int result = (hsize == (aint) fwrite(amsdos_header, 1, hsize, ff)) ? SaveRAM(ff, start, length) : 0;
	fclose(ff);
	return result;
}


// all arguments must be sanitized by caller (this just writes data block into opened file)
bool SaveDeviceMemory(FILE* file, const size_t start, const size_t length) {
	return (length == fwrite(Device->Memory + start, 1, length, file));
}


// start and length must be sanitized by caller
bool SaveDeviceMemory(const fs::path & fname, const size_t start, const size_t length) {
	FILE* ff;
	if (!FOPEN_ISOK(ff, fname, "wb")) Error("opening file for write", fname.u8string().c_str(), FATAL);
	AddDeleteOnError(fname);
	bool res = SaveDeviceMemory(ff, start, length);
	fclose(ff);
	return res;
}


int SaveHobeta(const fs::path & fname, const char* fhobname, aint start, aint length) {
	unsigned char header[0x11];
	int i;

	if (0x10000 < start + length) length = 0;
	if (length <= 0) {		// non-positive length works as offset from "end of RAM"
		length = (0x10000 + length) - start;
	}
	if (length <= 0) {
		ErrorInt("invalid length", length);
		return 0;
	}

	memset(header,' ',9);
	i = strlen(fhobname);
	if (i > 1)
	{
		const char *ext = strrchr(fhobname, '.');
		if (ext && ext[1])
		{
			header[8] = ext[1];
			i = ext-fhobname;
		}
	}
	memcpy(header, fhobname, std::min(i,8));

	if (header[8] == 'B')	{
		header[0x09] = (unsigned char)(length & 0xff);
		header[0x0a] = (unsigned char)(length >> 8);
	} else	{
		header[0x09] = (unsigned char)(start & 0xff);
		header[0x0a] = (unsigned char)(start >> 8);
	}

	header[0x0b] = (unsigned char)(length & 0xff);
	header[0x0c] = (unsigned char)(length >> 8);
	header[0x0d] = 0;
	if (header[0x0b] == 0) {
		header[0x0e] = header[0x0c];
	} else {
		header[0x0e] = header[0x0c] + 1;
	}
	length = header[0x0e] * 0x100;
	int chk = 0;
	for (i = 0; i <= 14; chk = chk + (header[i] * 257) + i,i++) {
		;
	}
	header[0x0f] = (unsigned char)(chk & 0xff);
	header[0x10] = (unsigned char)(chk >> 8);

	FILE* ff;
	if (!FOPEN_ISOK(ff, fname, "wb")) {
		Error("opening file for write", fname.u8string().c_str(), FATAL);
	}
	AddDeleteOnError(fname);

	int result = (17 == fwrite(header, 1, 17, ff)) && SaveRAM(ff, start, length);
	fclose(ff);
	return result;
}

EReturn ReadFile() {
	while (ReadLine()) {
		const auto& repeats = CurrentPass().repeats;
		const bool isInsideDupCollectingLines = !repeats.empty() && !repeats.top().IsInWork;
		if (!isInsideDupCollectingLines) {
			// check for ending of IF/IFN/... block (keywords: ENDIF, ELSE and ELSEIF)
			char* p = line;
			SkipBlanks(p);
			if ('.' == *p) ++p;
			EReturn retVal = END;
			if (cmphstr(p, "elseif")) retVal = ELSEIF;
			if (cmphstr(p, "else")) retVal = ELSE;
			if (cmphstr(p, "endif")) retVal = ENDIF;
			if (END != retVal) {
				// one of the end-block keywords was found, don't parse it as regular line
				// but just substitute the rest of it and return end value of the keyword
				++CompiledCurrentLine;
				lp = ReplaceDefine(p);		// skip any empty substitutions and comments
				substitutedLine = line;		// for listing override substituted line with source
				if (ENDIF != retVal) ListFile();	// do the listing for ELSE and ELSEIF
				return retVal;
			}
		}
		ParseLineSafe();
	}
	return END;
}


EReturn SkipFile() {
	int iflevel = 0;
	while (ReadLine()) {
		char* p = line;
		if (isLabelStart(p) && !Options::syx.IsPseudoOpBOF) {
			// this could be label, skip it (the --dirbol users can't use label + IF/... inside block)
			while (islabchar(*p)) ++p;
			if (':' == *p) ++p;
		}
		SkipBlanks(p);
		if ('.' == *p) ++p;
		if (cmphstr(p, "if") || cmphstr(p, "ifn") || cmphstr(p, "ifused") ||
			cmphstr(p, "ifnused") || cmphstr(p, "ifdef") || cmphstr(p, "ifndef")) {
			++iflevel;
		} else if (cmphstr(p, "endif")) {
			if (iflevel) {
				--iflevel;
			} else {
				++CompiledCurrentLine;
				lp = ReplaceDefine(p);		// skip any empty substitutions and comments
				substitutedLine = line;		// override substituted listing for ENDIF
				return ENDIF;
			}
		} else if (cmphstr(p, "else")) {
			if (!iflevel) {
				++CompiledCurrentLine;
				lp = ReplaceDefine(p);		// skip any empty substitutions and comments
				substitutedLine = line;		// override substituted listing for ELSE
				ListFile();
				return ELSE;
			}
		} else if (cmphstr(p, "elseif")) {
			if (!iflevel) {
				++CompiledCurrentLine;
				lp = ReplaceDefine(p);		// skip any empty substitutions and comments
				substitutedLine = line;		// override substituted listing for ELSEIF
				ListFile();
				return ELSEIF;
			}
		} else if (cmphstr(p, "lua")) {		// lua script block detected, skip it whole
			// with extra custom while loop, to avoid confusion by `if/...` inside lua scripts
			ListFile(true);
			while (ReadLine()) {
				p = line;
				SkipBlanks(p);
				if (cmphstr(p, "endlua")) break;
				ListFile(true);
			}
		}
		ListFile(true);
	}
	return END;
}

int ReadLineNoMacro(bool SplitByColon) {
	if (!CurrentPass().sourceActive || !ReadBufData()) return 0;
	ReadBufLine(false, SplitByColon);
	return 1;
}

int ReadLine(bool SplitByColon) {
	auto& replays = CurrentPass().replays;
	if (CurrentPass().sourceActive && !replays.empty()) {	// read MACRO lines, if macro is being emitted
		const auto* replayLine = replays.top();
		if (!replayLine || !replayLine->string) return 0;
		assert(!sourcePosStack.empty());
		sourcePosStack.back() = replayLine->source;
		STRCPY(line, LINEMAX, replayLine->string);
		substitutedLine = line;		// reset substituted listing
		eolComment = NULL;			// reset end of line comment
		replays.top() = replayLine->next;
		return 1;
	}
	return ReadLineNoMacro(SplitByColon);
}

int ReadFileToCStringsList(CStringsList*& f, const char* end) {
	// f itself should be already NULL, not resetting it here
	CStringsList** s = &f;
	bool SplitByColon = true;
	while (ReadLineNoMacro(SplitByColon)) {
		++CompiledCurrentLine;
		char* p = line;
		SkipBlanks(p);
		if ('.' == *p) ++p;
		if (cmphstr(p, end)) {		// finished, read rest after end marker into line buffers
			lp = ReplaceDefine(p);
			return 1;
		}
		*s = new CStringsList(line);
		s = &((*s)->next);
		ListFile(true);
		// Try to ignore colons inside lua blocks... this is far from bulletproof, but should improve it
		if (SplitByColon && cmphstr(p, "lua")) {
			SplitByColon = false;
		} else if (!SplitByColon && cmphstr(p, "endlua")) {
			SplitByColon = true;
		}
	}
	return 0;
}

void OpenExpFile() {
	assert(nullptr == FP_ExportFile);			// this should be the first and only call to open it
	if (!Options::ExportFName.has_filename()) return;	// no export file name provided, skip opening
	if (FOPEN_ISOK(FP_ExportFile, Options::ExportFName, "w")) return;
	// not adding to --cleanonerror, this is not binary output file
	Error("opening file for write", Options::ExportFName.u8string().c_str(), ALL);
}

void WriteLabelEquValue(const char* name, aint value, FILE* f) {
	if (nullptr == f) return;
	char lnrs[16],* l = lnrs;
	STRCPY(temp, LINEMAX-2, name);
	STRCAT(temp, LINEMAX-1, ": EQU ");
	STRCAT(temp, LINEMAX-1, "0x");
	PrintHex32(l, value); *l = 0;
	STRCAT(temp, LINEMAX-1, lnrs);
	STRCAT(temp, LINEMAX-1, "\n");
	fputs(temp, f);
}

void WriteExp(const char* n, aint v) {
	WriteLabelEquValue(n, v, FP_ExportFile);
}

constexpr const aint HEX_RECORD_MAX = 16;
static uint8_t hexBytes[HEX_RECORD_MAX];
static aint hexCnt = 0;
static aint hexAddress = 0;				// original address where buffered data starts

static void WriteHexRecord(const uint8_t block_type, const uint16_t address = 0, const uint8_t length = 0, const uint8_t* data = nullptr) {
	assert(0x00 == block_type || 0x01 == block_type || 0x03 == block_type);	// currently supported block types
	assert((0 == length) || ((nullptr != data) && length <= HEX_RECORD_MAX));

	static char hexTxt[] { ":llaaaabbddddddddddddddddddddddddddddddddcc\n" };
						//  :10123400484558206F6E6C790A70657220313620FF\n\0
	static_assert(1+(1+2+1+HEX_RECORD_MAX+1)*2+2 == sizeof(hexTxt));

	char* toTxt = hexTxt + 1;
	PrintHex(toTxt, length, 2);
	PrintHex(toTxt, address, 4);
	PrintHex(toTxt, block_type, 2);
	uint8_t crc = -length - ((address >> 8) & 255) - (address & 255) - block_type;
	for (uint8_t i = 0; i < length; ++i) {
		PrintHex(toTxt, data[i], 2);
		crc -= data[i];
	}
	PrintHex(toTxt, crc, 2);
	*toTxt++ = '\n';
	*toTxt++ = 0;
	fputs(hexTxt, FP_HEX);
}

static void FlushHexBuffer() {
	assert(nullptr != FP_HEX && 0 <= hexCnt && hexCnt <= HEX_RECORD_MAX);
	if (0 == hexCnt) return;			// buffer is already empty
	WriteHexRecord(0x00, hexAddress, hexCnt, hexBytes);
	hexCnt = 0;
}

bool OpenHex(const fs::path & fname) {
	if (!fname.has_filename()) return false;
	if (nullptr != FP_HEX) {
		Error("HEX output is already active, can't open for file", fname.u8string().c_str(), SUPPRESS);
		return false;
	}
	if ("-" == fname) {
		if (stdout == FP_RAW) {
			Error("Directing both --raw and --hex to stdout will produce mixed/corrupted output", nullptr, ALL);
			return false;
		}
		FP_HEX = stdout;
		fflush(stdout);
		switchStdOutIntoBinaryMode();
	} else if (!FOPEN_ISOK(FP_HEX, fname, "wb")) {
		// use fopen "w" mode to get CRLF EOLs on mingw windows build.
		// To make CI testing simpler and force world into *NIX LF way there is "wb" right now
		Error("opening HEX file for write", fname.u8string().c_str());
		return false;
	} else {
		AddDeleteOnError(fname);
	}
	hexCnt = 0;
	return true;
}

void EmitToHex(const uint8_t mc) {
	assert(0 <= hexCnt && hexCnt < HEX_RECORD_MAX);
	if (hexAddress + hexCnt != CurrentPass().CurAddress) FlushHexBuffer();	// flush buffer if there is address jump
	if (0 == hexCnt) hexAddress = CurrentPass().CurAddress;					// set current address of buffer at beginning
	hexBytes[hexCnt++] = mc;
	if (HEX_RECORD_MAX == hexCnt) FlushHexBuffer();				// buffer is full, write hex record
}

bool CloseHex(const aint start) {
	if (nullptr == FP_HEX) return false;
	FlushHexBuffer();					// write remaining buffer (if any)
	if (0 <= start) {					// write start address if it was provided
		hexBytes[0] = static_cast<uint8_t>(start >> 24);
		hexBytes[1] = static_cast<uint8_t>(start >> 16);
		hexBytes[2] = static_cast<uint8_t>(start >>  8);
		hexBytes[3] = static_cast<uint8_t>(start >>  0);
		WriteHexRecord(0x03, 0x0000, 4, hexBytes);
	}
	WriteHexRecord(0x01);				// write EOF record
	if (stdout != FP_HEX) fclose(FP_HEX);
	FP_HEX = nullptr;
	return true;
}

bool SaveHex(const fs::path & fname, aint start, aint length, aint start_adr) {
	if (!DeviceID) return false;
	if (!OpenHex(fname)) return false;
	assert(0 <= start && start <= 0xFFFF && 1 <= length && start + length <= 0x1'0000);
	//unsigned int addadr = 0,save = 0;
	for (int i = 0; i < Device->SlotsCount; ++i) {
		CDeviceSlot* slot = Device->GetSlot(i);
		if (start < slot->Address) return false;	// shouldn't be possible
		while (start < slot->Address + slot->Size) {
			aint save = std::min(length, slot->Size - (start - slot->Address));
			while (HEX_RECORD_MAX <= save) {
				WriteHexRecord(0x00, start, HEX_RECORD_MAX, slot->Page->RAM + (start - slot->Address));
				start += HEX_RECORD_MAX;
				length -= HEX_RECORD_MAX;
				save -= HEX_RECORD_MAX;
			}
			if (0 < save) {
				WriteHexRecord(0x00, start, save, slot->Page->RAM + (start - slot->Address));
				start += save;
				length -= save;
			}
			if (length <= 0) {
				assert(0 == hexCnt);				// this is only active HEX writer, the buffer should/must be empty
				hexCnt = 0;							// but make sure the HEXOUT buffer is empty to reuse CloseHex()
				return CloseHex(start_adr);
			}
		}
	}
	return false;									// shouldn't be possible
}

/////// source-level-debugging support by Ckirby

static FILE* FP_SourceLevelDebugging = NULL;
static char sldMessage[LINEMAX2];
static const char* WriteToSld_noSymbol = "";
static char sldMessage_sourcePos[1024];
static char sldMessage_definitionPos[1024];
static const char* sldMessage_posFormat = "%d:%d:%d";	// at +3 is "%d:%d" and at +6 is "%d"
static std::vector<std::string> sldCommentKeywords;

static void WriteToSldFile_TextFilePos(char* buffer, const TextFilePos & pos) {
	int offsetFormat = !pos.colBegin ? 6 : !pos.colEnd ? 3 : 0;
	snprintf(buffer, 1024-1, sldMessage_posFormat + offsetFormat, pos.line, pos.colBegin, pos.colEnd);
}

static void OpenSldImp(const fs::path & sldFilename) {
	if (!sldFilename.has_filename()) return;
	if (!FOPEN_ISOK(FP_SourceLevelDebugging, sldFilename, "w")) {
		Error("opening file for write", sldFilename.u8string().c_str(), FATAL);
	}
	// not adding to --cleanonerror, this is not binary output file
	fputs("|SLD.data.version|1\n", FP_SourceLevelDebugging);
	if (0 < sldCommentKeywords.size()) {
		fputs("||K|KEYWORDS|", FP_SourceLevelDebugging);
		bool notFirst = false;
		for (auto keyword : sldCommentKeywords) {
			if (notFirst) fputs(",", FP_SourceLevelDebugging);
			notFirst = true;
			fputs(keyword.c_str(), FP_SourceLevelDebugging);
		}
		fputs("\n", FP_SourceLevelDebugging);
	}
}

// will write result directly into Options::SourceLevelDebugFName
static void OpenSld_buildDefaultNameIfNeeded() {
	// check if SLD file name is already explicitly defined, or default is wanted
	if (Options::SourceLevelDebugFName.has_filename() || !Options::IsDefaultSldName) return;
	// name is still empty, and default is wanted, create one (start with "out" or first source name)
	ConstructDefaultFilename(Options::SourceLevelDebugFName, "sld.txt", false);
}

// returns true only in the LASTPASS and only when "sld" file was specified by user
// and only when assembling is in "virtual DEVICE" mode (for "none" device no tracing is emitted)
bool IsSldExportActive() {
	return (nullptr != FP_SourceLevelDebugging && DeviceID);
}

void OpenSld() {
	// check if source-level-debug file is already opened
	if (nullptr != FP_SourceLevelDebugging) return;
	// build default filename if not explicitly provided, and default was requested
	OpenSld_buildDefaultNameIfNeeded();
	// check if any lines were parsed in pass 2
	// if none, skip opening SLD file to not clutter output directory in completely invalid runs like missing source files
	if (CompiledCurrentLine <= 0) {
		Warning("No SLD file created because no lines assembled", Options::SourceLevelDebugFName.u8string().c_str());
		return;
	}
	// try to open it if not opened yet
	OpenSldImp(Options::SourceLevelDebugFName);
}

void CloseSld() {
	if (!FP_SourceLevelDebugging) return;
	fclose(FP_SourceLevelDebugging);
	FP_SourceLevelDebugging = nullptr;
}

void WriteToSldFile(int pageNum, int value, char type, const char* symbol) {
	// SLD line format:
	// <file name>|<source line>|<definition file>|<definition line>|<page number>|<value>|<type>|<data>\n
	//
	// * string <file name> can't be empty (empty is for specific "control lines" with different format)
	//
	// * unsigned <source line> when <file name> is not empty, line number (in human way starting at 1)
	// The actual format is "%d[:%d[:%d]]", first number is always line. If second number is present,
	// that's the start column (in bytes), and if also third number is present, that's end column.
	//
	// * string <definition file> where the <definition line> was defined, if empty, it's equal to <file name>
	//
	// * unsigned <definition line> explicit zero value in regular source, but inside macros
	// the <source line> keeps pointing at line emitting the macro, while this value points
	// to source with actual definitions of instructions/etc (nested macro in macro <source line>
	// still points at the top level source which initiated it).
	// The format is again "%d[:%d[:%d]]" same as <source line>, optionally including the columns data.
	//
	// * int <value> is not truncated to page range, but full 16b Z80 address or even 32b value (equ)
	//
	// * string <data> content depends on char <type>:
	// 'T' = instruction Trace, empty data
	// 'D' = EQU symbol, <data> is the symbol name ("label")
	// 'F' = function label, <data> is the symbol name
	// 'L' = label, <data> contains label parts
	// 'Z' = device (memory model) changed, <data> has special custom formatting
	//
	// 'Z' device <data> format:
	// pages.size:<page size>,pages.count:<page count>,slots.count:<slots count>[,slots.adr:<slot0 adr>,...,<slotLast adr>]
	// unsigned <page size> is also any-slot size in current version.
	// unsigned <page count> and <slots count> define how many pages/slots there are
	// uint16_t <slotX adr> is starting address of slot memory region in Z80 16b addressing
	//
	// specific lines (<file name> string was empty):
	// |SLD.data.version|<version number>
	// <version number> is SLD file format version, currently should be 0
	// ||<anything till EOL>
	// comment line, not to be parsed
	if (nullptr == FP_SourceLevelDebugging || !type) return;
	if (nullptr == symbol) symbol = WriteToSld_noSymbol;

	assert(!sourcePosStack.empty());
	const aint sldSwapSrcPos = CurrentPass().sldSwapSrcPos;
	const bool outside_source = (sourcePosStack.size() <= size_t(IncludeLevel));
	const bool has_def_pos = !outside_source && (size_t(IncludeLevel + 1) < sourcePosStack.size());
	const TextFilePos & curPos = (sldSwapSrcPos <= 0) ?
										(outside_source ? sourcePosStack.back() : sourcePosStack.at(IncludeLevel)) :
										sourcePosStack.back();
	const TextFilePos & defPos =  (sldSwapSrcPos <= 0) ?
										(has_def_pos ? sourcePosStack.back() : TextFilePos()) :
										((outside_source || !has_def_pos) ? TextFilePos() : sourcePosStack.at(IncludeLevel));

	const char* macroFN = defPos.filename && strcmp(defPos.filename, curPos.filename) ? defPos.filename : "";
	WriteToSldFile_TextFilePos(sldMessage_sourcePos, curPos);
	WriteToSldFile_TextFilePos(sldMessage_definitionPos, defPos);
	snprintf(sldMessage, LINEMAX2, "%s|%s|%s|%s|%d|%d|%c|%s\n",
				curPos.filename, sldMessage_sourcePos, macroFN, sldMessage_definitionPos,
				pageNum, value, type, symbol);
	fputs(sldMessage, FP_SourceLevelDebugging);
}

void SldAddCommentKeyword(const char* keyword) {
	if (nullptr == keyword || !keyword[0]) {
		if (LASTPASS == pass) Error("[SLDOPT COMMENT] invalid keyword", lp, SUPPRESS);
		return;
	}
	if (1 == pass) {
		auto begin = sldCommentKeywords.cbegin();
		auto end = sldCommentKeywords.cend();
		// add keyword only if it is new (not included yet)
		if (std::find(begin, end, keyword) == end) sldCommentKeywords.push_back(keyword);
	}
}

void SldTrackComments() {
	assert(eolComment && IsSldExportActive());
	if (!eolComment[0]) return;
	for (auto keyword : sldCommentKeywords) {
		if (strstr(eolComment, keyword.c_str())) {
			page_t pageNum = Page->Number;
			if (DISP_NONE != CurrentPass().dispMode) {
				pageNum = LABEL_PAGE_UNDEFINED != CurrentPass().dispPageNum ? CurrentPass().dispPageNum : Device->GetPageOfA16(CurrentPass().CurAddress);
			}
			WriteToSldFile(pageNum, CurrentPass().CurAddress, 'K', eolComment);
			return;
		}
	}
}

/////// Breakpoints list (for different emulators)
static struct SBreakpointsFileConfig {
	fs::path filename;
	EBreakpointsFile type = BPSF_UNREAL;
	TextFilePos sourcePos;
} breakpointsConfig;
static FILE* FP_BreakpointsFile = nullptr;
static int breakpointsCounter;

void ConfigureBreakpointsFile(const fs::path& filename, EBreakpointsFile type) {
	if (!filename.has_filename()) {
		Error("empty filename", filename.u8string().c_str(), EARLY);
		return;
	}
	if (breakpointsConfig.filename.has_filename()) {
		Error("breakpoints file was already opened", nullptr, EARLY);
		return;
	}
	breakpointsConfig = {filename, type, sourcePosStack.back()};
}

void BreakpointsInitPass() {
	if (LASTPASS != pass) {
		breakpointsConfig = {};
		return;
	}
	if (!breakpointsConfig.filename.has_filename()) return;
	if (!FOPEN_ISOK(FP_BreakpointsFile, breakpointsConfig.filename, "w")) {
		sourcePosStack.push_back(breakpointsConfig.sourcePos);
		Error("opening file for write", breakpointsConfig.filename.u8string().c_str());
		sourcePosStack.pop_back();
		return;
	}
	// not adding to --cleanonerror, this is not binary output file
	breakpointsCounter = 0;
	if (BPSF_FUSE == breakpointsConfig.type) {
		fprintf(FP_BreakpointsFile, "del\n");
	}
}

static void CloseBreakpointsFile() {
	if (!FP_BreakpointsFile) return;
	if (BPSF_MAME == breakpointsConfig.type) fputs("g\n", FP_BreakpointsFile);
	fclose(FP_BreakpointsFile);
	FP_BreakpointsFile = nullptr;
}

void WriteBreakpoint(const aint val, const char* ifP) {
	if (!FP_BreakpointsFile) {
		WarningById(W_BP_FILE);
		return;
	}
	++breakpointsCounter;
	check16u(val);
	switch (breakpointsConfig.type) {
		case BPSF_UNREAL:
			if (ifP == NULL) {
				fprintf(FP_BreakpointsFile, "x0=0x%04X\n", val&0xFFFF);
			} else {
			    Warning("Conditional breakpoints not (yet) supported for Unreal");
			}
			break;
		case BPSF_MAME:		// technically "0x" can be omitted for MAME, but it also shouldn't hurt
			if (ifP == NULL) {
				fprintf(FP_BreakpointsFile, "bp 0x%04X\n", val&0xFFFF);
			} else {
				fprintf(FP_BreakpointsFile, "bp 0x%04X,%s\n", val&0xFFFF, ifP);
			}
			break;
		case BPSF_ZESARUX:
			if (1 == breakpointsCounter) fputs(" --enable-breakpoints ", FP_BreakpointsFile);
			if (100 < breakpointsCounter) {
				Warning("Maximum amount of 100 breakpoints has been already reached, this one is ignored");
				break;
			}
			if (ifP == NULL) {
				fprintf(FP_BreakpointsFile, "--set-breakpoint %d \"PC=%d\" ", breakpointsCounter, val&0xFFFF);
			} else {
			    Warning("Conditional breakpoints not (yet) supported for Zesarux");
			}
			break;
		case BPSF_FUSE:
			if (ifP == NULL) {
			    fprintf(FP_BreakpointsFile, "br 0x%04X\n", val&0xFFFF);
			} else {
			    fprintf(FP_BreakpointsFile, "br 0x%04X if %s\n", val&0xFFFF, ifP);
			}
			break;
	}

}
//eof sjio.cpp
