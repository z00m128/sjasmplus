/*
Permission to use, copy, modify, and/or distribute this software for any purpose
with or without fee is hereby granted.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY
AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT,
INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS
OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER
TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE
OF THIS SOFTWARE.
*/

#ifdef ADD_UNIT_TESTS

#include "../sjasm/sjdefs.h"
#include "UnitTest++/UnitTest++.h"
#include <chrono>

TEST(Sanity) {			// just to verify the UnitTest++ test runner works
	CHECK_EQUAL(1, 1);
}

TEST(DefineTable_ReplaceTruncatesAtLineBreak) {
	CDefineTable defines;
	for (const char* value : { "value\nignored", "value\rignored" }) {
		defines.RemoveAll();
		CHECK_EQUAL(1, defines.Replace("name", value));
		CHECK_EQUAL("value", defines.Get("name"));
		defines.Replace("name", "previous");
		CHECK_EQUAL(0, defines.Replace("name", value));
		CHECK_EQUAL("value", defines.Get("name"));
	}
}

TEST(DefineTable_ResetFromScalarDefinesSkipsArrays) {
	CDefineTable source, target;
	source.Add("scalar", "value", nullptr);
	source.Add("array", "", new CStringsList("item"));
	target.Add("old", "", new CStringsList("old item"));
	CHECK(nullptr != target.Get("old"));
	CHECK(nullptr != target.DefArrayList);

	target.ResetFromScalarDefines(source);
	CHECK(nullptr == target.DefArrayList);
	CHECK(nullptr == target.Get("old"));
	CHECK(nullptr == target.Get("array"));
	CHECK_EQUAL("value", target.Get("scalar"));
}

TEST(Support_GetTickCount) {
	const auto before = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	const auto actual = SJ_getTickCount();
	const auto after = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();
	CHECK(before <= actual);
	CHECK(actual <= after);
}

TEST(Support_ProcessArgv_NoArguments) {
	for (int count : { -1, 0, 1 }) {
		std::vector<std::string> storage;
		std::vector<char*> pointers;
		CHECK(SJ_processArgv(count, nullptr, storage, pointers));
		CHECK(storage.empty());
		CHECK(pointers.empty());
	}
}

TEST(Support_ProcessArgv_SkipsExecutable) {
	char option[] = "--unittest";
	char* arguments[] = { nullptr, option, nullptr };
	std::vector<std::string> storage;
	std::vector<char*> pointers;
	CHECK(SJ_processArgv(2, arguments, storage, pointers));
	CHECK_EQUAL(1UL, pointers.size());
	if (1 == pointers.size()) CHECK_EQUAL("--unittest", pointers[0]);
}

TEST(Reader_GetNumericValue_IntBased_1) {
	// for 100% coverage (this error state can't be currently reached through ASM file)
	aint val = 0xBADF00D;
	char p[1] = "";
	char* lp = p;
	CHECK_EQUAL(false, GetNumericValue_IntBased(lp, p, val, 10));
	CHECK_EQUAL(0, val);
}

TEST(Reader_GetNumericValue_IntBased_2) {
	// for 100% coverage (this error state can't be currently reached through ASM file)
	aint val = 0xBADF00D;
	char p[] = "42";
	char* lp = p;
	CHECK_EQUAL(false, GetNumericValue_IntBased(lp, p+3, val, 10));	// hit zero-terminator as digit
	CHECK_EQUAL(42, val);
}

TEST(Reader_GetNumericValue_IntBased_3) {
	// for 100% coverage (this error state can't be currently reached through ASM file)
	aint val = 0xBADF00D;
	char p[] = "41+";
	char* lp = p;
	CHECK_EQUAL(false, GetNumericValue_IntBased(lp, p+3, val, 10));	// hit non alpha-num char as digit
	CHECK_EQUAL(41, val);
}

#endif
