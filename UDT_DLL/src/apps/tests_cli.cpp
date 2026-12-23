#include "tests.hpp"
#include "uberdemotools.h"
extern "C"
{
#include "json.h"
}
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>

#if 1

UDT_TEST_FILE("CLI");

static json json_root_get_array(const char* jsonString, const char* keyName)
{
	const json keyNode = json_get(jsonString, keyName);
	if(json_type(keyNode) != JSON_ARRAY)
	{
		ThrowException("JSON key %s is not an array", keyName);
	}

	return keyNode;
}

static int json_object_get_int(json node, const char* keyName)
{
	const json keyNode = json_object_get(node, keyName);
	if(json_type(keyNode) != JSON_NUMBER)
	{
		ThrowException("JSON key %s is not an integer", keyName);
	}
	const int value = json_int(keyNode);

	return value;
}

static bool json_object_get_bool(json node, const char* keyName)
{
	const json keyNode = json_object_get(node, keyName);
	if(json_type(keyNode) != JSON_FALSE &&
		json_type(keyNode) != JSON_TRUE)
	{
		ThrowException("JSON key %s is not an boolean", keyName);
	}
	const bool value = json_bool(keyNode);

	return value;
}

static json json_object_get_array(json node, const char* keyName)
{
	const json keyNode = json_object_get(node, keyName);
	if(json_type(keyNode) != JSON_ARRAY)
	{
		ThrowException("JSON key %s is not an array", keyName);
	}

	return keyNode;
}

static json json_object_get_string(json node, const char* keyName)
{
	const json keyNode = json_object_get(node, keyName);
	if(json_type(keyNode) != JSON_STRING)
	{
		ThrowException("JSON key %s is not a string", keyName);
	}

	return keyNode;
}

static json json_array_get_object(json node, size_t index)
{
	const json objNode = json_array_get(node, index);
	if(json_type(objNode) != JSON_OBJECT)
	{
		ThrowException("JSON array entry %d is not an object", (int)index);
	}

	return objNode;
}

static bool json_is_null_or_empty_array(json node)
{
	UDT_ENSURE(json_type(node) == JSON_NULL || json_type(node) == JSON_ARRAY);
	if(json_type(node) == JSON_ARRAY)
	{
		const u32 size = (u32)json_array_count(node);
		UDT_ENSURE(size == 0);
	}

	return true;
}

static void Run(const char* exeName, const char* argsFormat, ...)
{
	static char cmd[8096];
	static char args[2048];
	va_list argList;
	va_start(argList, argsFormat);
	vsprintf(args, argsFormat, argList);
	va_end(argList);
#if defined(_WIN32)
	sprintf(cmd, "%s.exe %s", exeName, args);
#else
	sprintf(cmd, "./%s %s", exeName, args);
#endif
	printf("> %s\n", cmd);
	system(cmd);
}

static bool ValidateCutGameStateRange(const char* jsonString, int startSec, int endSec)
{
	const json gsArrayNode = json_root_get_array(jsonString, "gameStates");
	UDT_ENSURE(json_array_count(gsArrayNode) == 1);
	const json gs0Node = json_array_get_object(gsArrayNode, 0);
	const int start = json_object_get_int(gs0Node, "startTime") / 1000;
	const int end = json_object_get_int(gs0Node, "endTime") / 1000;
	UDT_ENSURE(start == startSec);
	UDT_ENSURE(end == endSec || end == endSec - 1);

	return true;
}

static bool ValidatePlayerNames(const char* jsonString, const char** cleanPlayerNames)
{
	const json gsArrayNode = json_root_get_array(jsonString, "gameStates");
	UDT_ENSURE(json_array_count(gsArrayNode) == 1);
	const json gs0Node = json_array_get_object(gsArrayNode, 0);
	const json playerArrayNode = json_object_get_array(gs0Node, "players");
	json playerNode = json_first(playerArrayNode);
	while(json_type(playerNode) == JSON_OBJECT)
	{
		const int id = json_object_get_int(playerNode, "clientNumber");
		UDT_ENSURE(id >= 0 && id < ID_MAX_CLIENTS);
		UDT_ENSURE(cleanPlayerNames[id] != nullptr);

		const json nameNode = json_object_get_string(playerNode, "cleanName");
		UDT_ENSURE(json_string_compare(nameNode, cleanPlayerNames[id]) == 0);

		playerNode = json_next(playerNode);
	}

	return true;
}

struct Match
{
	int gameStateIndex;
	int startTimeMs;
	int endTimeMs;
};

static bool ValidateMatchRanges(const char* jsonString, u32 gameStateCount, u32 matchCount, const Match* matches)
{
	const json gsArrayNode = json_root_get_array(jsonString, "gameStates");
	UDT_ENSURE((u32)json_array_count(gsArrayNode) == gameStateCount);
	u8 found[256] = {};
	UDT_ENSURE((u32)UDT_COUNT_OF(found) >= matchCount);

	u32 totalMatchCount = 0;
	for(u32 jg = 0; jg < gameStateCount; ++jg)
	{
		const json gsNode = json_array_get_object(gsArrayNode, (size_t)jg);
		const json matchesNode = json_object_get_array(gsNode, "matches");
		const u32 gsMatchCount = (u32)json_array_count(matchesNode);
		if(gameStateCount == 1)
		{
			UDT_ENSURE(gsMatchCount == matchCount);
		}

		totalMatchCount += gsMatchCount;
		for(u32 jm = 0; jm < gsMatchCount; ++jm)
		{
			const json matchNode = json_array_get_object(matchesNode, (size_t)jm);
			const int startTimeMs = json_object_get_int(matchNode, "startTime");
			const int endTimeMs = json_object_get_int(matchNode, "endTime");
			const int startTime = startTimeMs / 1000;
			const int endTime = endTimeMs / 1000;
			bool foundThis = false;
			for(u32 m = 0; m < matchCount; ++m)
			{
				if(found[m])
				{
					continue;
				}

				const Match& match = matches[m];
				if(match.gameStateIndex == (int)jg &&
					abs(match.startTimeMs / 1000 - startTime) <= 1 &&
					abs(match.endTimeMs / 1000 - endTime) <= 1)
				{
					found[m] = 1;
					foundThis = true;
					break;
				}
			}

			UDT_ENSURE(foundThis);
		}
	}
	UDT_ENSURE(totalMatchCount == matchCount);

	u32 missingCount = 0;
	for(u32 i = 0; i < matchCount; ++i)
	{
		if(found[i] == 0)
		{
			missingCount++;
			fprintf(stderr, "Expected match at index %d was not found\n", (int)i);
		}
	}
	UDT_ENSURE(missingCount == 0);

	return true;
}

static bool ValidateMatchDurationInGameStates(const char* jsonString, int durationSec)
{
	const json gsArrayNode = json_root_get_array(jsonString, "gameStates");
	UDT_ENSURE((u32)json_array_count(gsArrayNode) == 1);

	const json gsNode = json_array_get_object(gsArrayNode, 0);
	const json matchesNode = json_object_get_array(gsNode, "matches");
	const u32 matchCount = (u32)json_array_count(matchesNode);
	UDT_ENSURE(matchCount == 1);

	const json matchNode = json_array_get_object(matchesNode, 0);
	const int startTimeMs = json_object_get_int(matchNode, "startTime");
	const int endTimeMs = json_object_get_int(matchNode, "endTime");
	const int durationMs = endTimeMs - startTimeMs;
	const int duration = durationMs / 1000;
	UDT_ENSURE(abs(duration - durationSec) <= 1);

	return true;
}

static bool ValidateMatchDurationInStats(const char* jsonString, int durationSec)
{
	const json statsArrayNode = json_root_get_array(jsonString, "matchStats");
	UDT_ENSURE((u32)json_array_count(statsArrayNode) == 1);

	const json statsNode = json_array_get_object(statsArrayNode, 0);
	const int startTimeMs = json_object_get_int(statsNode, "startTime");
	const int endTimeMs = json_object_get_int(statsNode, "endTime");
	const int durationMs = endTimeMs - startTimeMs;
	const int duration = durationMs / 1000;
	UDT_ENSURE(abs(duration - durationSec) <= 1);

	return true;
}

static bool ValidateMatchlessInGameStates(const char* jsonString)
{
	const json gsArrayNode = json_get(jsonString, "gameStates");
	UDT_ENSURE((u32)json_array_count(gsArrayNode) == 1);

	const json gsNode = json_array_get_object(gsArrayNode, 0);
	const json matchesNode = json_object_get(gsNode, "matches");
	UDT_ENSURE(json_is_null_or_empty_array(matchesNode));

	return true;
}

static bool ValidateMatchlessInStats(const char* jsonString)
{
	const json statsArrayNode = json_get(jsonString, "matchStats");
	UDT_ENSURE(json_is_null_or_empty_array(statsArrayNode));

	return true;
}

static bool TestMatchRanges(const char* demoFilePath, u32 gameStateCount, u32 matchCount, const Match* matches)
{
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=g \"%s/%s\"", ctx.DemoDir, demoFilePath);
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	UDT_ENSURE(ValidateMatchRanges(jsonString, gameStateCount, matchCount, matches));

	return true;
}

static bool TestMatchDuration(const char* demoFilePath, int durationSec)
{
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=gs \"%s/%s\"", ctx.DemoDir, demoFilePath);
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	UDT_ENSURE(ValidateMatchDurationInGameStates(jsonString, durationSec));
	UDT_ENSURE(ValidateMatchDurationInStats(jsonString, durationSec));

	return true;
}

static bool TestMatchless(const char* demoFilePath)
{
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=gs \"%s/%s\"", ctx.DemoDir, demoFilePath);
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	UDT_ENSURE(ValidateMatchlessInGameStates(jsonString));
	UDT_ENSURE(ValidateMatchlessInStats(jsonString));

	return true;
}

struct DemoTakerCapture
{
	int gameStateIndex;
	int startTimeSec; // can be a bit approximate...
	int durationMs;   // will be exact as it's read from a server echo/print message
};

static bool TestDemoTakerCaptures(const char* demoFilePath, const DemoTakerCapture* captures, u32 captureCount)
{
	const char* const jsonString = RunAndCaptureOutput("UDT_captures", "-c -b=0 \"%s/%s\"",
		ctx.DemoDir,
		demoFilePath);
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	const json allCapturesNode = json_root_get_array(jsonString, "allCaptures");
	UDT_ENSURE(json_array_count(allCapturesNode) == 1); // single demo -> single map
	const json mapNode = json_array_get_object(allCapturesNode, 0);
	const json capturesNode = json_object_get_array(mapNode, "captures");

	u8 found[256] = {};
	UDT_ENSURE(captureCount <= (u32)UDT_COUNT_OF(found));
	for(u32 i = 0; i < captureCount; i++)
	{
		const DemoTakerCapture& cap = captures[i];
		const json captureNode = json_array_get_object(capturesNode, (size_t)i);
		const int gsIndex = json_object_get_int(captureNode, "gameStateIndex");
		const int startTimeMs = json_object_get_int(captureNode, "startTime");
		const int durationMs = json_object_get_int(captureNode, "duration");
		const int startTime = startTimeMs / 1000;
		for(u32 j = 0; j < captureCount; j++)
		{
			if(found[j] != 0)
			{
				continue;
			}

			if(cap.gameStateIndex == gsIndex &&
				cap.durationMs == durationMs &&
				abs(cap.startTimeSec - startTime) <= 1)
			{
				found[j] = 1;
				break;
			}
		}
	}

	u32 missingCount = 0;
	for(u32 i = 0; i < captureCount; i++)
	{
		if(found[i] == 0)
		{
			missingCount++;
			fprintf(stderr, "Expected capture at index %d was not found\n", (int)i);
		}
	}
	UDT_ENSURE(missingCount == 0);

	return true;
}

struct Capture
{
	int gameStateIndex;
	int captureTimeSec; // can be a bit approximate...
	int durationMs;     // will be exact as it's read from a server echo/print message
	int playerIndex;
	const char* cleanPlayerName;
	bool baseToBase;
	bool demoTaker;
	bool spectatedPlayer;
};

static bool TestCaptures(const char* demoFilePath, const Capture* captures, u32 captureCount)
{
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=f \"%s/%s\"", ctx.DemoDir, demoFilePath);
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	
	const json capturesNode = json_root_get_array(jsonString, "captures");
	UDT_ENSURE(json_array_count(capturesNode) == captureCount);

	u8 found[256] = {};
	UDT_ENSURE(captureCount <= (u32)UDT_COUNT_OF(found));
	for(u32 i = 0; i < captureCount; i++)
	{
		const Capture& cap = captures[i];
		const json captureNode = json_array_get_object(capturesNode, (size_t)i);
		const int gsIndex = json_object_get_int(captureNode, "gameStateIndex");
		const int startTimeMs = json_object_get_int(captureNode, "pickUpTime");
		const int endTimeMs = json_object_get_int(captureNode, "captureTime");
		const int playerIndex = json_object_get_int(captureNode, "playerIndex");
		const json playerNameNode = json_object_get_string(captureNode, "playerName");
		const bool baseToBase = json_object_get_bool(captureNode, "baseToBase");
		const bool demoTaker = json_object_get_bool(captureNode, "demoTaker");
		const bool spectatedPlayer = json_object_get_bool(captureNode, "spectatedPlayer");
		const int endTime = endTimeMs / 1000;
		const int durationMs = endTimeMs - startTimeMs;
		for(u32 j = 0; j < captureCount; j++)
		{
			if(found[j] != 0)
			{
				continue;
			}

			if(cap.gameStateIndex == gsIndex &&
				cap.durationMs == durationMs &&
				abs(cap.captureTimeSec - endTime) <= 1)
			{
				if(cap.playerIndex == playerIndex &&
					json_string_compare(playerNameNode, cap.cleanPlayerName) == 0 &&
					cap.baseToBase == baseToBase &&
					cap.demoTaker == demoTaker &&
					cap.spectatedPlayer == spectatedPlayer)
				{
					found[j] = 1;
					break;
				}
				else
				{
					// almost got it
					UDT_DEBUG_BREAK();
				}
			}
		}
	}

	u32 missingCount = 0;
	for(u32 i = 0; i < captureCount; i++)
	{
		if(found[i] == 0)
		{
			missingCount++;
			fprintf(stderr, "Expected capture at index %d was not found\n", (int)i);
		}
	}
	UDT_ENSURE(missingCount == 0);

	return true;
}

UDT_TEST("cut/chat/demo_pack_1/1T")
{
	Run("UDT_cutter", "c -s=10 -e=10 -t=1 \"-c=%s/cut_by_chat_waxed.cfg\" \"-o=%s\" \"%s/demo_pack_1\"",
		ctx.DemoDir, ctx.OutTempDir.Path, ctx.DemoDir);
	ctx.OutTempDir.ListFiles();
	const auto& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 6);
	UDT_ENSURE(AreDirectoriesEqual(ctx.OutTempDir.Path, fmt("%s/demo_pack_1_cut_by_waxed_output", ctx.DemoDir)));
}

UDT_TEST("cut/chat/demo_pack_1/16T")
{
	Run("UDT_cutter", "c -s=10 -e=10 -t=16 \"-c=%s/cut_by_chat_waxed.cfg\" \"-o=%s\" \"%s/demo_pack_1\"",
		ctx.DemoDir, ctx.OutTempDir.Path, ctx.DemoDir);
	ctx.OutTempDir.ListFiles();
	const auto& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 6);
	UDT_ENSURE(AreDirectoriesEqual(ctx.OutTempDir.Path, fmt("%s/demo_pack_1_cut_by_waxed_output", ctx.DemoDir)));
}

UDT_TEST("cut/time/minqlx_wrong_cut_time_42_653.dm_91")
{
	Run("UDT_cutter", "t -g=0 -s=42 -e=653 \"-o=%s\" \"%s/minqlx_wrong_cut_time_42_653.dm_91\"", ctx.OutTempDir.Path, ctx.DemoDir);
	ctx.OutTempDir.ListFiles();
	const auto& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 1);
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=g \"%s\"", newFiles[0].Path.GetPtr());
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	UDT_ENSURE(ValidateCutGameStateRange(jsonString, 42, 653));
}

UDT_TEST("cut/time/cuts_entire_demo_2526_2536.dm_68")
{
	const int startSec = ServerTimeSec(25, 26);
	const int endSec = ServerTimeSec(25, 36);
	const int realEndSec = ServerTimeSec(25, 32);
	Run("UDT_cutter", "t -g=0 -s=%d -e=%d \"-o=%s\" \"%s/%s\"",
		startSec, endSec, ctx.OutTempDir.Path, ctx.DemoDir, "cuts_entire_demo_2526_2536.dm_68");
	ctx.OutTempDir.ListFiles();
	const auto& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 1);
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=g \"%s\"", newFiles[0].Path.GetPtr());
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	UDT_ENSURE(ValidateCutGameStateRange(jsonString, startSec, realEndSec));
}

UDT_TEST("cut/time/enemy_has_no_name_512_537.dm_68")
{
	const int startSec = ServerTimeSec(5, 12);
	const int endSec = ServerTimeSec(5, 37);
	Run("UDT_cutter", "t -g=0 -s=%d -e=%d \"-o=%s\" \"%s/%s\"",
		startSec, endSec, ctx.OutTempDir.Path, ctx.DemoDir, "enemy_has_no_name_512_537.dm_68");
	ctx.OutTempDir.ListFiles();
	const auto& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 1);
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=g \"%s\"", newFiles[0].Path.GetPtr());
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	UDT_ENSURE(ValidateCutGameStateRange(jsonString, startSec, endSec));
	const char* playerNames[ID_MAX_CLIENTS] =
	{
		"#ugq",
		"sim the sppoky ghost", // <-- "sim" with the old QL clan parsing enabled
		"venim",
		"oranje",
		"rush",
		"Sooint",
		"Benroads",
		"ofnlut_"
	};
	UDT_ENSURE(ValidatePlayerNames(jsonString, playerNames));
}

UDT_TEST("captures/ctf_with_overtime.dm_91")
{
	const DemoTakerCapture captures[] =
	{
		{ 0, 910391 / 1000, 12034 },
		{ 0,  94778 / 1000, 30722 }
	};

	TestDemoTakerCaptures("dm_91/ctf_with_overtime.dm_91", captures, (u32)UDT_COUNT_OF(captures));
}

UDT_TEST("timeshifter/1v1_cpm24_myT_vs_kwong_shaftlift_up_to_ya_health.dm_68")
{
	const char* const inDemo = "dm_68_cpma/1v1_cpm24_myT_vs_kwong_shaftlift_up_to_ya_health.dm_68";
	const char* const refDemo = "dm_68_cpma/1v1_cpm24_myT_vs_kwong_shaftlift_up_to_ya_health_timeshifted_2.dm_68";
	Run("UDT_timeshifter", "-s=2 \"-o=%s\" \"%s/%s\"", ctx.OutTempDir.Path, ctx.DemoDir, inDemo);
	ctx.OutTempDir.ListFiles();
	const udtVMArray<udtFileInfo>& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 1);
	UDT_ENSURE(newFiles[0].Path.GetPtr() != NULL);
	UDT_ENSURE(newFiles[0].Name.GetPtr() != NULL);
	UDT_ENSURE(AreFilesEqual(newFiles[0].Path.GetPtrSafe(""), fmt("%s/%s", ctx.DemoDir, refDemo)));
}

UDT_TEST("json/captures/ctf.dm_90")
{
#define TS(M, S) (matchStart + ServerTimeSec(M, S) * 1000) / 1000
	const int matchStart = 1284400; // 21:24.400
	const Capture captures[] =
	{
		{ 0, TS(0, 32), 14003,  8, "fAiRyCaKe", true, false, false },
		{ 0, TS(1,  7), 15430,  8, "fAiRyCaKe", true, false, false },
		{ 0, TS(1, 41),  8984,  8, "fAiRyCaKe", true, false, false },
		{ 0, TS(2,  9), 11126,  8, "fAiRyCaKe", true, false, false },
		{ 0, TS(2, 49), 14471,  8, "fAiRyCaKe", true, false, false },
		{ 0, TS(3, 22), 15662,  3, "evakills",  true, false, false },
		{ 0, TS(5,  6), 95302, 14, "hated_one", true, false, false },
		{ 0, TS(5, 28), 12431,  8, "fAiRyCaKe", true, false, false },
		{ 0, TS(6,  3),  8960,  8, "fAiRyCaKe", true, false, false }
	};
#undef TS

	TestCaptures("dm_90/ctf.dm_90", captures, (u32)UDT_COUNT_OF(captures));
}

UDT_TEST("json/captures/ctf_scores_ctf.dm_73")
{
#define TS(M, S) ServerTimeSec(M, S)
	const Capture captures[] =
	{
		// base pickup, demo taker, spectated player
		{ 0, TS(12, 46), 22233, 10, "whaz",   true,  false, false }, //  2:14
		{ 0, TS(15, 22),  8772,  4, "br1ck",  false, false, false }, //  4:50
		{ 0, TS(28, 15),  6395,  2, "l1nkin", false, false, false }  // 17:43
	};
#undef TS

	TestCaptures("dm_73/ctf_scores_ctf.dm_73", captures, (u32)UDT_COUNT_OF(captures));
}

UDT_TEST("json/captures/ctf_ctfscores.dm_73")
{
#define TS(M, S) ServerTimeSec(M, S)
	const Capture captures[] =
	{
		// base pickup, demo taker, spectated player
		{ 0, TS(32, 17), 15795, 0, "sparks", true,  false, false }, //  8:49
		{ 0, TS(35,  7), 14043, 1, "id_",    true,  false, false }, // 11:39
		{ 0, TS(35, 33),  3923, 4, "rapha",  false, true,  true },  // 12:05
		{ 0, TS(36, 11),  9089, 4, "rapha",  false, true,  true },  // 12:43
		{ 0, TS(38, 26), 12025, 3, "br1ck",  true,  false, false }, // 14:58
		{ 0, TS(39, 45), 16602, 1, "id_",    true,  false, false }, // 16:17
		{ 0, TS(40, 49),  6442, 4, "rapha",  false, true,  true }   // 17:20
	};
#undef TS

	TestCaptures("dm_73/ctf_ctfscores.dm_73", captures, (u32)UDT_COUNT_OF(captures));
}

UDT_TEST("json/captures/CTFS-myT-q3wcp16-2014_11_25-22_38_29.dm_68")
{
#define TS(M, S) ServerTimeSec(M, S)
	const Capture captures[] =
	{
		// base pickup, demo taker, spectated player
		{ 0, 339574 / 1000,  7218, 1, "naper", true,  false, false },
		{ 0, 363895 / 1000,  7320, 3, "/b5k/", true,  false, false },
		{ 0, 401944 / 1000,   526, 5, "myT",   false, true,  true },
		{ 0, 424120 / 1000,  6533, 3, "/b5k/", true,  false, false },
		{ 0, 471046 / 1000, 17490, 5, "myT",   false, true,  true },
		{ 0, 492958 / 1000,  6191, 3, "/b5k/", true,  false, false },
		{ 0, 643372 / 1000,  7119, 3, "/b5k/", false, false, false }
	};
#undef TS

	TestCaptures("demo_pack_1/CTFS-myT-q3wcp16-2014_11_25-22_38_29.dm_68", captures, (u32)UDT_COUNT_OF(captures));
}

UDT_TEST("json/matches/CPMA/myT(POV)-vs-Sylver-akumacpm1a-2014_11_20-00_47_43.dm_68")
{
	const Match matches[] =
	{
		{ 0, 128506, 728479 } // 10m
	};

	TestMatchRanges(
		"demo_pack_1/myT(POV)-vs-Sylver-akumacpm1a-2014_11_20-00_47_43.dm_68",
		1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/CPMA/CTFS-ojfc-01-2014_11_21-23_55_38.dm_68")
{
	// Game state can flip between in-progress and countdown *during a match*.
#define TS(M, S) ServerTimeSec(M, S) * 1000
	const Match matches[] =
	{
		{ 0, 35215, TS(3,54) } // 0:35 -> 3:54 (~3m 19s)
	};
#undef TS

	TestMatchRanges(
		"demo_pack_1/CTFS-ojfc-01-2014_11_21-23_55_38.dm_68",
		1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/CPMA/timed_over_time.dm_68")
{
	const Match matches[] =
	{
		{ 0, 86860, 266842 } // 1m + 2m
	};

	TestMatchRanges("dm_68_cpma/timed_over_time.dm_68", 1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/CPMA/forfeit_with_neg_score.dm_68")
{
	const Match matches[] =
	{
		{ 0, 29341, 49834 } // 20s
	};

	TestMatchRanges("dm_68_cpma/forfeit_with_neg_score.dm_68", 1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/CPMA/3_matches_2_gamestates.dm_68")
{
#define TS(M, S) ServerTimeSec(M, S) * 1000
	const Match matches[] =
	{
		{ 0, 19540, 212854 }, // 0, 0:19 -> 3:32 (3m 13s)
		{ 0, TS(4,5), TS(7,46) }, // 0, 4:05 -> 7:46 (3m 41s)
		{ 1, 45610, 645583 } // 1, 0:45 -> 10:45 (10m)
	};
#undef TS

	TestMatchRanges("dm_68_cpma/3_matches_2_gamestates.dm_68", 2, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/VQ3/baseq3_1_map_2_matches.dm_68")
{
	const Match matches[] =
	{
		{ 0, 194081, 194081 + 60000 }, // 3:14 -> 4:14 (1m)
		{ 0, 292854, 292854 + 60000 }  // 4:52 -> 5:52 (1m)
	};

	TestMatchRanges("baseq3_1_map_2_matches.dm_68", 1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/Edawn/edawn_1_map_2_matches.dm_68")
{
	const Match matches[] =
	{
		{ 0, 76861, 76861 + 60000 }, // 1:16 -> 2:16 (1m)
		{ 0, 183549, 183549 + 60000 } // 3:03 -> 4:03 (1m)
	};

	TestMatchRanges("edawn_1_map_2_matches.dm_68", 1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/CPMA/cpma_2_maps_1_match_per_map.dm_68")
{
#define TS(M, S) ServerTimeSec(M, S) * 1000
	const Match matches[] =
	{
		{ 0, 175136, TS(3,14) }, // 2:55 -> 3:14 (~19s)
		{ 1, 214476, TS(3,56) } // 3:34 -> 3:56 (~22s)
	};
#undef TS

	TestMatchRanges("cpma_2_maps_1_match_per_map.dm_68", 2, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/CPMA/demo_pack_1/duels")
{
	// These are all full 10 minutes matches.
	// @NOTE: myT(POV)-vs-naper-pukka3tourney2-2014_11_19-18_37_56.dm_68
	// Config string 672 (CS_CPMA_GAME_INFO) is updated during the intermission.
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-naper-courage-b9-2014_11_20-01_18_18.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-naper-cpm24-2014_11_19-18_24_49.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-naper-hektik-2014_11_20-02_03_44.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-naper-pukka3tourney2-2014_11_19-18_37_56.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-naper-pukka3tourney2-2014_11_20-01_40_48.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-Sylver-akumacpm1a-2014_11_20-00_47_43.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-Sylver-courage-b9-2014_11_20-01_02_20.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-Sylver-cpm15-2014_11_20-01_51_47.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-Sylver-industrial-2014_11_20-00_35_10.dm_68", 600));
	UDT_ENSURE(TestMatchDuration("demo_pack_1/myT(POV)-vs-Sylver-pukka3tourney2-2014_11_20-01_29_46.dm_68", 600));
}

UDT_TEST("json/matches/CPMA/demo_pack_1/CTFS")
{
	UDT_ENSURE(TestMatchDuration("demo_pack_1/CTFS-ojfc-06-2014_11_21-23_59_56.dm_68", 186)); // 0:43 -> 3:49
	UDT_ENSURE(TestMatchDuration("demo_pack_1/CTFS-ojfc-01-2014_11_21-23_55_38.dm_68", 199)); // 0:35 -> 3:54
	UDT_ENSURE(TestMatchDuration("demo_pack_1/CTFS-myT-ojfc-09-2014_11_21-23_35_49.dm_68", 279)); // 2:50 -> 7:29
}

UDT_TEST("json/matches/CPMA/special")
{
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/forfeit_with_comebacks.dm_68", 136)); // 1:07 -> 3:23
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/forfeit_with_neg_score.dm_68", 20)); // 0:29 -> 0:49
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/no_over_time_tied.dm_68", 60)); // 4:49 -> 5:49
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/sudden_death_over_time.dm_68", 63)); // 2:28 -> 3:31
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/timed_over_time.dm_68", 180)); // 1:26 -> 4:26
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/ca.dm_68", 317)); // 7:46 -> 13:03
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/ftag.dm_68", 50)); // 8:53 -> 9:43
	UDT_ENSURE(TestMatchDuration("dm_68_cpma/hm.dm_68", 62)); // 2:53 -> 3:55
	UDT_ENSURE(TestMatchless("dm_68_cpma/da_sl0_sl3_sl0.dm_68")); // DA has no matches.
}

UDT_TEST("json/matches/OSP/old")
{
	UDT_ENSURE(TestMatchDuration("dm_48/duel.dm_48", 15 * 60));
	UDT_ENSURE(TestMatchDuration("dm_48/tdm.dm_48", 20 * 60));
	UDT_ENSURE(TestMatchDuration("dm3/duel.dm3", 15 * 60));
	UDT_ENSURE(TestMatchDuration("dm3/tdm.dm3", 20 * 60));
}

UDT_TEST("json/matches/QL")
{
	UDT_ENSURE(TestMatchDuration("dm_73/ca_cascores.dm_73", 9 * 60 + 24)); // blue wins after 9:24
	UDT_ENSURE(TestMatchDuration("dm_73/ca_scores.dm_73", 12 * 60 + 53)); // blue wins after 12:53
	UDT_ENSURE(TestMatchDuration("dm_73/ca_scores_ca.dm_73", 7 * 60 + 56)); // red wins after 7:56
	UDT_ENSURE(TestMatchDuration("dm_73/ctf_ctfscores.dm_73", 20 * 60));
	UDT_ENSURE(TestMatchDuration("dm_73/ctf_scores_ctf.dm_73", 20 * 60));
	UDT_ENSURE(TestMatchDuration("dm_73/duel_scores.dm_73", 10 * 60));
	UDT_ENSURE(TestMatchDuration("dm_73/duel_scores_dscores.dm_73", 10 * 60));
	UDT_ENSURE(TestMatchDuration("dm_73/duel_server_pause.dm_73", 10 * 60 + 19)); // ref pause: 19 seconds
	UDT_ENSURE(TestMatchDuration("dm_73/tdm_tdmscores.dm_73", 20 * 60));
	UDT_ENSURE(TestMatchDuration("dm_73/tdm_tdmscores2.dm_73", 5 * 60 + 57)); // forfeited after 5:57	
	UDT_ENSURE(TestMatchDuration("dm_90/ca_lots_of_commands_1.dm_90", 1435)); // blue wins after 22:36, 2:44 -> 26:39, 1435s w/ timeouts
	UDT_ENSURE(TestMatchDuration("dm_90/ctf.dm_90", 6 * 60 + 3)); // red wins after 6:03
	UDT_ENSURE(TestMatchDuration("dm_90/duel_forfeit_spectator.dm_90", 1 * 60 + 25)); // forfeit after 1:25
	UDT_ENSURE(TestMatchDuration("dm_90/ffa.dm_90", 7 * 60 + 59)); // 7:59
	UDT_ENSURE(TestMatchDuration("dm_90/rr.dm_90", 2 * 60 + 39)); // 2:39
	UDT_ENSURE(TestMatchDuration("dm_90/tdm_forfeit_while_winning.dm_90", 58)); // forfeit after 58s
	UDT_ENSURE(TestMatchDuration("dm_91/ctf_with_overtime.dm_91", 22 * 60 + 12)); // 2:12 overtime
	UDT_ENSURE(TestMatchDuration("dm_91/duel.dm_91", 10 * 60));
	UDT_ENSURE(TestMatchDuration("dm_91/duel_forfeit_disconnect.dm_91", 450)); // 0:45 -> 8:15
	UDT_ENSURE(TestMatchDuration("dm_91/tdm.dm_91", 20 * 60));
	UDT_ENSURE(TestMatchDuration("dm_91/tdm_timeouts_mercylimit.dm_91", 1546)); // 11:47 -> 37:33
}

UDT_TEST("json/matches/RtCW/rtcwpro_stopwatch.dm_60")
{
	// single round, failed to set a time
	UDT_ENSURE(TestMatchDuration("dm_60/rtcwpro_stopwatch.dm_60", 10 * 60));
}

UDT_TEST("json/matches/RtCW/osp_stopwatch.dm_60")
{
#define TS(M, S) ServerTimeSec(M, S) * 1000
	const Match matches[] =
	{
		{ 0, 52788598, TS(886,20) }, // 879:48.598 -> 886:20
		{ 0, 53263848, TS(894,15) }  // 887:43.848 -> 894:15
	};
#undef TS

	TestMatchRanges("dm_60/osp_stopwatch.dm_60", 1, (u32)UDT_COUNT_OF(matches), matches);
}

UDT_TEST("json/matches/RtCW/wolfpro_stopwatch.dm_60")
{
#define TS(M, S) ServerTimeSec(M, S) * 1000
	const Match matches[] =
	{
		{ 0, 2551050, TS(48,16) }, // 42:31.050 -> 48:16
		{ 0, 2988450, TS(55,33) }, // 49:48.450 -> 55:33 (34?)
		{ 0, 3403250, TS(62,11) }, // 56:43.250 -> 62:11
		{ 0, 3796950, TS(68,20) }  // 63:16.950 -> 68:20
	};
#undef TS

	TestMatchRanges("dm_60/wolfpro_stopwatch.dm_60", 1, (u32)UDT_COUNT_OF(matches), matches);
}

#endif
