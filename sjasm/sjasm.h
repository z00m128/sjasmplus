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

#ifndef __SJASM
#define __SJASM

enum EOutputVerbosity { OV_ALL = 0, OV_WARNING, OV_ERROR, OV_NONE, OV_LST };

namespace Options {

	// which lines should made it into listing: all, active (not skipped by IF false), only-if-has-machine-code
	enum ELstType { LST_T_ALL, LST_T_ACTIVE, LST_T_MC_ONLY };

	// how file names are displayed in errors, listings, SLD, ...: just base name, relative to launch dir, full absolute path
	enum EFileVerbosity { FNAME_BASE, FNAME_LAUNCH_REL, FNAME_ABSOLUTE };

	typedef struct STerminalColorSequences {
		const char * end, * display, * warning, * error, * bold;
	} STerminalColorSequences;

	// structure to group all options affecting parsing syntax
	typedef struct SSyntax {
		bool		IsPseudoOpBOF;
		bool		IsReversePOP;
		bool		FakeEnabled;
		bool		FakeWarning;	// accessed also by io_err.cpp implementation for W_FAKE warning state
		bool		IsListingSuspended;
		ELstType	ListingType;
		bool		CaseInsensitiveInstructions;
		bool		WarningsAsErrors;
		bool		Is_M_Memory;
		bool		IsSubwordSubstitution;
		int			MemoryBrackets;	// 0 = [] enabled (default), 1 = [] disabled, 2 = [] required
		int			IsNextEnabled;	// 0 = OFF, 1 = ordinary NEXT, 2 = CSpect emulator extensions
		bool		(*MultiArg)(char*&);	// function checking if multi-arg delimiter is next

		SSyntax() : IsPseudoOpBOF(false), IsReversePOP(false), FakeEnabled(true), FakeWarning(false),
					IsListingSuspended(false), ListingType(LST_T_ALL),
					CaseInsensitiveInstructions(false), WarningsAsErrors(false),
					Is_M_Memory(false), IsSubwordSubstitution(true),
					MemoryBrackets(0), IsNextEnabled(0), MultiArg(&comma) {}
		bool isMultiArgPlainComma() const { return &comma == MultiArg; }

	// preservation utils, the push will also reset current syntax to defaults
		static void resetCurrentSyntax();	// resets current syntax to defaults
		static void pushCurrentSyntax();	// pushes current syntax
		static bool popSyntax();			// restores the syntax from previous push
		static void restoreSystemSyntax();	// restores the syntax (ahead of pass), and empties the syntax stack
	private:
		static std::stack<SSyntax> syxStack;	// previous syntax
	} SSyntax;

	extern const STerminalColorSequences* tcols;
	extern std::filesystem::path OutPrefix;
	extern std::filesystem::path SymbolListFName;
	extern std::filesystem::path ListingFName;
	extern std::filesystem::path ExportFName;
	extern std::filesystem::path DestinationFName;
	extern std::filesystem::path HEXFName;
	extern std::filesystem::path RAWFName;
	extern std::filesystem::path UnrealLabelListFName;
	extern std::filesystem::path CSpectMapFName;
	extern int CSpectMapPageSize;
	extern std::filesystem::path SourceLevelDebugFName;
	extern bool IsDefaultSldName;

	extern EOutputVerbosity OutputVerbosity;
	extern bool IsLabelTableInListing;
	extern bool IsDefaultListingName;
	extern EFileVerbosity FileVerbosity;
	extern bool AddLabelListing;
	extern bool NoDestinationFile;
	extern SSyntax syx;
	extern bool IsI8080;			// "i8080" CPU mode (must be set at CLI, blocks others)
	extern bool IsLR35902;			// "Sharp LR35902" CPU mode (must be set at CLI, blocks others)
	extern bool IsLongPtr;
	extern bool SortSymbols;
	extern bool IsBigEndian;		// true when hosting platform is big-endian
	extern bool DeleteOnError;

	// emit virtual labels in LABELSLIST, that have only 64ki address and no page
	// format is then `:ADDR label`, starting from colon, then 16bit address, then label.
	extern bool EmitVirtualLabels;

	extern std::vector<std::filesystem::path> IncludeDirsList;
	extern CDefineTable CmdDefineTable;

	void SetTerminalColors(bool enabled);

	// returns true if fakes are completely disabled, false when they are enabled
	// showMessage=true: will also display error/warning (use when fake ins. is emitted)
	// showMessage=false: can be used to silently check if fake instructions are even possible
	bool noFakes(bool showMessage = true);

	int parseSyntaxOptions(int n, char** options);	// returns index of failed option or "n"==OK
		//options[n] must contain nullptr (and it must be valid index)
} // eof namespace Options

extern std::vector<CDeviceDef*> DefDevices;
extern CDevice *Devices;
extern CDevice *Device;
extern CDevicePage *Page;
extern char* DeviceID;

//*current* full file name (used as full for CurSourcePos when `--fullpath`)
//content at this pointer is immutable and valid till assembler exits, so you can archive/reuse it
//for example SLD tracing remembers original file where macro was defined by using pointer into this
extern fullpath_p_t fileNameFull;

// extend
extern char* lp, line[LINEMAX], temp[LINEMAX], * bp;
extern char sline[LINEMAX2], sline2[LINEMAX2], * substitutedLine, * eolComment;
// the "substitutedLine" may be overriden to point back to un-substituted line, it's only "decorative" for Listing purposes

typedef struct SSource {
	char fname[MAX_PATH];
	stdin_log_t* stdin_log;	// buffer for STDIN option, to replay input in 2nd+ pass

// 	SSource();
	SSource() = delete;
	SSource(SSource && src);
	SSource(const char* fname);
	SSource(int);		// constructor for "stdin" type of source ("int" just to distinct it)
	~SSource();
} SSource;

extern std::vector<SSource> sourceFiles;

enum EEncoding { ENCDOS, ENCWIN };
enum EDispMode { DISP_NONE = 0, DISP_ACTIVE = 1, DISP_INSIDE_RELOCATE = 2 };

class CPassContext {
	aint predefinedCounter = 0;
	int macroExpansionSerial = 0;

public:
	bool sourceActive = false;
	bool skipNextListing = false;
	int replayDepth = 0;
	int listAddress = 0;
	aint lastListedLine = -1;
	uint32_t maxSourceLine = 0;
	EEncoding sourceEncoding = ENCWIN;
	aint blockCommentDepth = 0;
	bool isLabelNotFound = false;
	bool isSubstituting = false;
	aint CurAddress = 0;
	EDispMode dispMode = DISP_NONE;
	int dispAddress = 0;
	int dispPageNum = LABEL_PAGE_UNDEFINED;
	aint deviceDirectivesCount = 0;
	TextFilePos firstDeviceSourcePos;
	CMacroTable macros;
	CMacroDefineTable macroArgs;
	const char* macroLabelPrefix = nullptr;
	CStructureTable structures;
	std::stack<SRepeatStack> repeats;
	std::stack<CStringsList*> replays;
	source_positions_t::size_type smartSmcIndex = 0;
	aint sldSwapSrcPos = 0;
	aint sourceBlockLevel = -2;
	char moduleName[LINEMAX]{};
	std::string vorlab = "_";
	std::string lastParsedLabel;
	aint lastParsedLabelLine = 0;

	void ResetMainLabelPrefix();
	aint nextPredefinedCounter() { return predefinedCounter++; }
	int nextMacroExpansionSerial() { return macroExpansionSerial++; }
};

CPassContext& CurrentPass();

extern int pass, ErrorCount, WarningCount, IncludeLevel;
extern int StartAddress;
extern byte* MemoryPointer;
extern source_positions_t sourcePosStack;
extern source_positions_t smartSmcLines;
extern aint CompiledCurrentLine, destlen, size;

void ExitASM(int p);

extern CLabelTable LabelTable;
extern CTemporaryLabelTable TemporaryLabelTable;
extern CDefineTable DefineTable;

#endif
//eof sjasm.h
