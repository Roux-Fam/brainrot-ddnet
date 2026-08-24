#include <engine/shared/json.h>

#include <gtest/gtest.h>

TEST(Json, Escape)
{
	char aBuf[128];
	char aSmall[2];
	char aSix[6];
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), ""), "");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "a"), "a");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\n"), "\\n");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\\"), "\\\\"); // https://www.xkcd.com/1638/
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "\x1b"), "\\u001b"); // escape
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "愛"), "愛");
	EXPECT_STREQ(EscapeJson(aBuf, sizeof(aBuf), "😂"), "😂");

	// Truncations
	EXPECT_STREQ(EscapeJson(aSmall, sizeof(aSmall), "\\"), "");
	EXPECT_STREQ(EscapeJson(aSix, sizeof(aSix), "\x01"), "");
	EXPECT_STREQ(EscapeJson(aSix, sizeof(aSix), "aaaaaa"), "aaaaa");
}

TEST(Json, Int64)
{
	static constexpr char s_aJson[] = "{\"value\":5324480000}";
	json_value *pJson = JsonParse(s_aJson, sizeof(s_aJson) - 1);
	ASSERT_NE(pJson, nullptr);
	const json_value *pValue = json_object_get(pJson, "value");
	ASSERT_EQ(pValue->type, json_integer);
	EXPECT_EQ(json_int64_get(pValue), 5324480000LL);
	json_value_free(pJson);
}
