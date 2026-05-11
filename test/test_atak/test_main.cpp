#include "MeshTypes.h"
#include "TestUtil.h"
#include "meshUtils.h"
#include "meshtastic/atak.pb.h"
#include "modules/AtakPluginModule.h"
#include <memory>
#include <string.h>
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

// ───────────────────────── pb_string_length tests ─────────────────────────
//
// These exercise the embedded-NUL handling in pb_string_length() that was
// added when ATAK callsigns containing 0x00 bytes (e.g. ANDROID UIDs) were
// truncating mid-string.

/**
 * Test normal string without embedded nulls
 * Should behave the same as strlen() for regular strings
 */
void test_normal_string(void)
{
    char test_str[32] = "Hello World";
    size_t expected = 11; // strlen("Hello World")
    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(expected, result);
}

/**
 * Test empty string
 * Should return 0 for empty string
 */
void test_empty_string(void)
{
    char test_str[32] = "";
    size_t expected = 0;
    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(expected, result);
}

/**
 * Test string with only trailing nulls
 * Common case - string followed by null padding
 */
void test_trailing_nulls(void)
{
    char test_str[32] = {0};
    strcpy(test_str, "Test");
    // test_str is now: "Test\0\0\0\0..." (4 chars + 28 nulls)
    size_t expected = 4;
    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(expected, result);
}

/**
 * Test string with embedded null byte
 * This is the critical bug case - strlen() would truncate at first null
 */
void test_embedded_null(void)
{
    char test_str[32] = {0};
    // Create string "ABC\0XYZ" (embedded null after C)
    test_str[0] = 'A';
    test_str[1] = 'B';
    test_str[2] = 'C';
    test_str[3] = '\0'; // embedded null
    test_str[4] = 'X';
    test_str[5] = 'Y';
    test_str[6] = 'Z';
    // Rest is already null from initialization

    // strlen would return 3, but pb_string_length should return 7
    size_t strlen_result = strlen(test_str);
    size_t pb_result = pb_string_length(test_str, sizeof(test_str));

    TEST_ASSERT_EQUAL_size_t(3, strlen_result); // strlen stops at first null
    TEST_ASSERT_EQUAL_size_t(7, pb_result);     // pb_string_length finds last non-null
}

/**
 * Test Android UID with embedded null bytes
 * Real-world case from bug report: ANDROID-e7e455b40002429d
 * The "00" in the UID represents 0x00 bytes that were truncating the string
 */
void test_android_uid_pattern(void)
{
    char test_str[32] = {0};
    // Simulate "ANDROID-e7e455b4" + 0x00 + 0x00 + "2429d"
    const char part1[] = "ANDROID-e7e455b4";
    strcpy(test_str, part1);
    size_t pos = strlen(part1);
    test_str[pos] = '\0';     // embedded null
    test_str[pos + 1] = '\0'; // another embedded null
    strcpy(test_str + pos + 2, "2429d");

    // The full UID should be 24 characters
    size_t strlen_result = strlen(test_str);
    size_t pb_result = pb_string_length(test_str, sizeof(test_str));

    TEST_ASSERT_EQUAL_size_t(16, strlen_result); // strlen truncates to "ANDROID-e7e455b4"
    TEST_ASSERT_EQUAL_size_t(23, pb_result);     // pb_string_length gets full length
}

/**
 * Test string with multiple embedded nulls
 * Edge case with several null bytes scattered through the string
 */
void test_multiple_embedded_nulls(void)
{
    char test_str[32] = {0};
    // Create "A\0B\0C\0D" (3 embedded nulls)
    test_str[0] = 'A';
    test_str[1] = '\0';
    test_str[2] = 'B';
    test_str[3] = '\0';
    test_str[4] = 'C';
    test_str[5] = '\0';
    test_str[6] = 'D';

    size_t strlen_result = strlen(test_str);
    size_t pb_result = pb_string_length(test_str, sizeof(test_str));

    TEST_ASSERT_EQUAL_size_t(1, strlen_result); // strlen stops at first null
    TEST_ASSERT_EQUAL_size_t(7, pb_result);     // pb_string_length finds all chars
}

/**
 * Test buffer completely filled with non-null characters
 * Edge case where string uses entire buffer
 */
void test_full_buffer(void)
{
    char test_str[8];
    // Fill entire buffer with 'X'
    memset(test_str, 'X', sizeof(test_str));

    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(8, result);
}

/**
 * Test buffer with all nulls
 * Should return 0
 */
void test_all_nulls(void)
{
    char test_str[32] = {0};
    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(0, result);
}

/**
 * Test single character followed by nulls
 * Minimal non-empty case
 */
void test_single_char(void)
{
    char test_str[32] = {0};
    test_str[0] = 'X';

    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(1, result);
}

/**
 * Test callsign field typical size
 * Test with typical ATAK callsign field size (64 bytes)
 */
void test_callsign_field_size(void)
{
    char test_str[64] = {0};
    strcpy(test_str, "CALLSIGN-123");

    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(12, result);
}

/**
 * Test with data at end of buffer
 * String with embedded null and data at very end
 */
void test_data_at_buffer_end(void)
{
    char test_str[10] = {0};
    test_str[0] = 'A';
    test_str[1] = '\0';
    test_str[8] = 'Z'; // Data near end
    test_str[9] = 'X'; // Data at end

    size_t result = pb_string_length(test_str, sizeof(test_str));
    TEST_ASSERT_EQUAL_size_t(10, result); // Should find the 'X' at position 9
}

// ───────────────── cloneTAKPacketData bounds-check tests ─────────────────
//
// Regression coverage for d374190a1 ("AtakPluginModule: bounds-check detail
// clone, fix pb_encode buffer size"). Pre-fix, an unauthenticated mesh peer
// could send a TAKPacket with a `detail` oneof whose declared size exceeded
// the 220-byte destination buffer; the unguarded memcpy was a stack-buffer
// overflow. The fix clamps `detailSize` before the copy.
//
// We exercise the production function via a friend-shim (UNIT_TEST gate in
// AtakPluginModule.h). cloneTAKPacketData() doesn't touch `this` state, so
// no global setup beyond initializeTestEnvironment() is required.

class AtakPluginTestShim : public AtakPluginModule
{
  public:
    meshtastic_TAKPacket call_cloneTAKPacketData(meshtastic_TAKPacket *t) { return cloneTAKPacketData(t); }
};

// detail buffer size advertised by the proto (PB_BYTES_ARRAY_T(220)). We sizeof
// a zero-initialized temporary so the test doesn't go stale if the proto's
// max byte-array size ever changes.
static size_t detail_buffer_max()
{
    meshtastic_TAKPacket probe = meshtastic_TAKPacket_init_zero;
    return sizeof(probe.payload_variant.detail.bytes);
}

/**
 * Detail clone with size = 0 — round-trips intact, sets the right oneof tag.
 */
void test_clone_detail_zero_size(void)
{
    AtakPluginTestShim shim;
    meshtastic_TAKPacket src = meshtastic_TAKPacket_init_zero;
    src.which_payload_variant = meshtastic_TAKPacket_detail_tag;
    src.payload_variant.detail.size = 0;

    meshtastic_TAKPacket cloned = shim.call_cloneTAKPacketData(&src);
    TEST_ASSERT_EQUAL_UINT(meshtastic_TAKPacket_detail_tag, cloned.which_payload_variant);
    TEST_ASSERT_EQUAL_size_t(0, cloned.payload_variant.detail.size);
}

/**
 * Detail clone with a typical undersized payload — copies verbatim.
 */
void test_clone_detail_undersized(void)
{
    AtakPluginTestShim shim;
    meshtastic_TAKPacket src = meshtastic_TAKPacket_init_zero;
    src.which_payload_variant = meshtastic_TAKPacket_detail_tag;
    src.payload_variant.detail.size = 50;
    for (size_t i = 0; i < 50; i++)
        src.payload_variant.detail.bytes[i] = (uint8_t)(i ^ 0xAA);

    meshtastic_TAKPacket cloned = shim.call_cloneTAKPacketData(&src);
    TEST_ASSERT_EQUAL_size_t(50, cloned.payload_variant.detail.size);
    for (size_t i = 0; i < 50; i++)
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i ^ 0xAA), cloned.payload_variant.detail.bytes[i]);
}

/**
 * Detail clone with size exactly equal to the buffer — boundary case, must
 * pass through unmodified (the bounds-check uses `>`, not `>=`).
 */
void test_clone_detail_exact_max(void)
{
    const size_t kDetailMax = detail_buffer_max();
    AtakPluginTestShim shim;
    meshtastic_TAKPacket src = meshtastic_TAKPacket_init_zero;
    src.which_payload_variant = meshtastic_TAKPacket_detail_tag;
    src.payload_variant.detail.size = kDetailMax;
    for (size_t i = 0; i < kDetailMax; i++)
        src.payload_variant.detail.bytes[i] = (uint8_t)(i & 0xFF);

    meshtastic_TAKPacket cloned = shim.call_cloneTAKPacketData(&src);
    TEST_ASSERT_EQUAL_size_t(kDetailMax, cloned.payload_variant.detail.size);
    for (size_t i = 0; i < kDetailMax; i++)
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(i & 0xFF), cloned.payload_variant.detail.bytes[i]);
}

/**
 * REGRESSION: detail clone with a peer-declared size > 220 must clamp to 220
 * and not corrupt memory. Pre-fix this was a stack-buffer overflow from any
 * unauthenticated mesh peer.
 *
 * If a future change drops the bounds-check, this test fails on the size
 * assertion (and likely also crashes / triggers ASAN, since memcpy reads
 * past the end of `src.payload_variant.detail.bytes`).
 */
void test_clone_detail_oversized_clamped(void)
{
    const size_t kDetailMax = detail_buffer_max();
    AtakPluginTestShim shim;
    meshtastic_TAKPacket src = meshtastic_TAKPacket_init_zero;
    src.which_payload_variant = meshtastic_TAKPacket_detail_tag;

    // Forge an oversized declared size — what an attacker would send.
    src.payload_variant.detail.size = (pb_size_t)(kDetailMax + 80);
    for (size_t i = 0; i < kDetailMax; i++)
        src.payload_variant.detail.bytes[i] = (uint8_t)(0xC0 + (i & 0x3F));

    meshtastic_TAKPacket cloned = shim.call_cloneTAKPacketData(&src);
    // Must be clamped to the buffer size, not the attacker-declared size.
    TEST_ASSERT_EQUAL_size_t(kDetailMax, cloned.payload_variant.detail.size);
    for (size_t i = 0; i < kDetailMax; i++)
        TEST_ASSERT_EQUAL_UINT8((uint8_t)(0xC0 + (i & 0x3F)), cloned.payload_variant.detail.bytes[i]);
}

void setup()
{
    initializeTestEnvironment();

    UNITY_BEGIN();
    RUN_TEST(test_normal_string);
    RUN_TEST(test_empty_string);
    RUN_TEST(test_trailing_nulls);
    RUN_TEST(test_embedded_null);
    RUN_TEST(test_android_uid_pattern);
    RUN_TEST(test_multiple_embedded_nulls);
    RUN_TEST(test_full_buffer);
    RUN_TEST(test_all_nulls);
    RUN_TEST(test_single_char);
    RUN_TEST(test_callsign_field_size);
    RUN_TEST(test_data_at_buffer_end);
    RUN_TEST(test_clone_detail_zero_size);
    RUN_TEST(test_clone_detail_undersized);
    RUN_TEST(test_clone_detail_exact_max);
    RUN_TEST(test_clone_detail_oversized_clamped);
    exit(UNITY_END());
}

void loop() {}
