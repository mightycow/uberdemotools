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

	return true;
}

UDT_TEST("cut/chat/demo_pack_1/16T")
{
	Run("UDT_cutter", "c -s=10 -e=10 -t=16 \"-c=%s/cut_by_chat_waxed.cfg\" \"-o=%s\" \"%s/demo_pack_1\"",
		ctx.DemoDir, ctx.OutTempDir.Path, ctx.DemoDir);
	ctx.OutTempDir.ListFiles();
	const auto& newFiles = ctx.OutTempDir.GetNewFiles();
	UDT_ENSURE(newFiles.GetSize() == 6);
	UDT_ENSURE(AreDirectoriesEqual(ctx.OutTempDir.Path, fmt("%s/demo_pack_1_cut_by_waxed_output", ctx.DemoDir)));

	return true;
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

	return true;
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

	return true;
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

	return true;
}

UDT_TEST("captures/ctf_with_overtime.dm_91")
{
	const DemoTakerCapture captures[] =
	{
		{ 0, 910391 / 1000, 12034 },
		{ 0,  94778 / 1000, 30722 }
	};

	return TestDemoTakerCaptures("dm_91/ctf_with_overtime.dm_91", captures, (u32)UDT_COUNT_OF(captures));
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

	return TestCaptures("dm_90/ctf.dm_90", captures, (u32)UDT_COUNT_OF(captures));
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

	return TestCaptures("dm_73/ctf_scores_ctf.dm_73", captures, (u32)UDT_COUNT_OF(captures));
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

	return TestCaptures("dm_73/ctf_ctfscores.dm_73", captures, (u32)UDT_COUNT_OF(captures));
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

	return TestCaptures("demo_pack_1/CTFS-myT-q3wcp16-2014_11_25-22_38_29.dm_68", captures, (u32)UDT_COUNT_OF(captures));
}

#if 0 // @TODO: these fail!

// @TODO: similar: edawn_1_map_2_matches.dm_68
UDT_TEST("json/matches/baseq3_1_map_2_matches.dm_68")
{
	const char* const jsonString = RunAndCaptureOutput("UDT_json", "-c -a=g \"%s/%s\"",
		ctx.DemoDir,
		"baseq3_1_map_2_matches.dm_68");
	UDT_ENSURE(jsonString != nullptr);
	UDT_ENSURE(json_valid(jsonString));
	json_parse(jsonString);
	const json gsArrayNode = json_root_get_array(jsonString, "gameStates");
	UDT_ENSURE(json_array_count(gsArrayNode) == 1);
	const json gs0Node = json_array_get_object(gsArrayNode, 0);
	const json matchNode = json_object_get_array(gs0Node, "matches");
	UDT_ENSURE(json_array_count(matchNode) == 2);
	// @TODO: check start and end times too...
}

#endif

#endif
