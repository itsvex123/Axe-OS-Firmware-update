#include <stdio.h>
#include <string.h>
#include "unity.h"

static void print_banner(const char *text);

void app_main(void)
{
    print_banner("Running all the registered tests");
    UNITY_BEGIN();
    unity_run_tests_by_tag("[not-on-qemu]", true);
    UNITY_END();

    // print_banner("Starting interactive test menu");
    /* This function will not return, and will be busy waiting for UART input.
     * Make sure that task watchdog is disabled if you use this function.
     */
    // unity_run_menu();

    fflush(stdout);
    return;
}

static void print_banner(const char *text)
{
    printf("\n#### %s #####\n\n", text);
}
#include "../../main/tasks/fresh_work.h"
TEST_CASE("fresh work ignores missing or reversed timestamps", "[fresh-work]")
{
    fresh_work_stats stats = {0};
    fresh_work_record(&stats, 0, 100);
    fresh_work_record(&stats, 200, 100);
    TEST_ASSERT_EQUAL_UINT32(0, stats.count);
    fresh_work_record(&stats, 100, 100);
    TEST_ASSERT_EQUAL_UINT32(1, stats.count);
    TEST_ASSERT_TRUE(stats.total_us == 0);
}
TEST_CASE("fresh work measures handoff and prevents overflow", "[fresh-work]")
{
    fresh_work_stats stats = {0};
    fresh_work_record(&stats, 100, 200);
    fresh_work_record(&stats, 100, 400);
    TEST_ASSERT_EQUAL_UINT32(2, stats.count);
    TEST_ASSERT_TRUE(stats.total_us == 400 && stats.max_us == 300);
    stats.count = UINT32_MAX;
    fresh_work_record(&stats, 1, 100);
    TEST_ASSERT_TRUE(stats.total_us == 400);
    stats.count = 0; stats.total_us = UINT64_MAX;
    fresh_work_record(&stats, 1, 100);
    TEST_ASSERT_EQUAL_UINT32(0, stats.count);
}
