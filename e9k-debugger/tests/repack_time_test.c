#include <assert.h>
#include <stdio.h>

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../deps/miniz/miniz.c"

static void
repack_time_test_check(int year, int month, int day, int hour, int minute, int second,
                      mz_uint16 expectedDate, mz_uint16 expectedTime)
{
    struct tm calendar;
    memset(&calendar, 0, sizeof(calendar));
    calendar.tm_year = year - 1900;
    calendar.tm_mon = month - 1;
    calendar.tm_mday = day;
    calendar.tm_hour = hour;
    calendar.tm_min = minute;
    calendar.tm_sec = second;
    calendar.tm_isdst = -1;
    time_t timestamp = mktime(&calendar);
    assert(timestamp != (time_t)-1);
    mz_uint16 dosDate = 0;
    mz_uint16 dosTime = 0;
    mz_zip_time_t_to_dos_time(timestamp, &dosTime, &dosDate);
    assert(dosDate == expectedDate);
    assert(dosTime == expectedTime);
}

int
main(void)
{
    repack_time_test_check(1978, 1, 1, 12, 30, 15, 33, 0);
    repack_time_test_check(1979, 12, 31, 23, 59, 59, 33, 0);
    repack_time_test_check(1980, 1, 1, 0, 0, 0, 33, 0);
    repack_time_test_check(2026, 11, 17, 12, 34, 57,
                          (46u << 9) | (11u << 5) | 17u,
                          (12u << 11) | (34u << 5) | 28u);
    repack_time_test_check(2107, 12, 31, 23, 59, 59, 65439, 49021);
    repack_time_test_check(2108, 1, 1, 0, 0, 0, 65439, 49021);
    puts("repack_time_test: passed");
    return 0;
}
