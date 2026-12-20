#if !defined(DEF_UTIL_H)
#define DEF_UTIL_H
#include <stdbool.h>
#include <stdint.h>
#include "system/util/str_types.h"

#define DEF_UTIL_LOW_HEAP_THRESHOLD			(uint32_t)(1000 * 1000 * 2.5)
#define DEF_UTIL_ARRAY_NUM_OF_ELEMENTS(x)	(uint32_t)(sizeof(x) / sizeof((x)[0]))
#define DEF_UTIL_S_TO_MS(s)					(uint64_t)(((uint64_t)(s)) * 1000)
#define DEF_UTIL_S_TO_US(s)					(uint64_t)(((uint64_t)(s)) * 1000000)
#define DEF_UTIL_S_TO_NS(s)					(uint64_t)(((uint64_t)(s)) * 1000000000)
#define DEF_UTIL_MS_TO_S(s)					(uint64_t)(((uint64_t)(s)) / 1000)
#define DEF_UTIL_MS_TO_US(s)				(uint64_t)(((uint64_t)(s)) * 1000)
#define DEF_UTIL_MS_TO_NS(s)				(uint64_t)(((uint64_t)(s)) * 1000000)
#define DEF_UTIL_US_TO_S(s)					(uint64_t)(((uint64_t)(s)) / 1000000)
#define DEF_UTIL_US_TO_MS(s)				(uint64_t)(((uint64_t)(s)) / 1000)
#define DEF_UTIL_US_TO_NS(s)				(uint64_t)(((uint64_t)(s)) * 1000)
#define DEF_UTIL_NS_TO_S(s)					(uint64_t)(((uint64_t)(s)) / 1000000000)
#define DEF_UTIL_NS_TO_MS(s)				(uint64_t)(((uint64_t)(s)) / 1000000)
#define DEF_UTIL_NS_TO_US(s)				(uint64_t)(((uint64_t)(s)) / 1000)
#define DEF_UTIL_S_TO_MS_D(s)				(double)(((double)(s)) * 1000.0)
#define DEF_UTIL_S_TO_US_D(s)				(double)(((double)(s)) * 1000000.0)
#define DEF_UTIL_S_TO_NS_D(s)				(double)(((double)(s)) * 1000000000.0)
#define DEF_UTIL_MS_TO_S_D(s)				(double)(((double)(s)) / 1000.0)
#define DEF_UTIL_MS_TO_US_D(s)				(double)(((double)(s)) * 1000.0)
#define DEF_UTIL_MS_TO_NS_D(s)				(double)(((double)(s)) * 1000000.0)
#define DEF_UTIL_US_TO_S_D(s)				(double)(((double)(s)) / 1000000.0)
#define DEF_UTIL_US_TO_MS_D(s)				(double)(((double)(s)) / 1000.0)
#define DEF_UTIL_US_TO_NS_D(s)				(double)(((double)(s)) * 1000.0)
#define DEF_UTIL_NS_TO_S_D(s)				(double)(((double)(s)) / 1000000000.0)
#define DEF_UTIL_NS_TO_MS_D(s)				(double)(((double)(s)) / 1000000.0)
#define DEF_UTIL_NS_TO_US_D(s)				(double)(((double)(s)) / 1000.0)

/**
 * @brief Initialize util API.
 * @return On success DEF_SUCCESS, on failure DEF_ERR_*.
 * @warning Thread dangerous (untested).
*/
uint32_t Util_init(void);

/**
 * @brief Uninitialize util API.
 * Do nothing if util API is not initialized.
 * @warning Thread dangerous (untested).
*/
void Util_exit(void);

/**
 * @brief Parse a file.
 * @param source_data (in) Text data.
 * @param expected_items (in) Expected elements.
 * @param out_data (out) Array for parsed data.
 * @return On success DEF_SUCCESS, on failure DEF_ERR_*.
 * @note Thread safe.
*/
uint32_t Util_parse_file(const char* source_data, uint32_t expected_items, Str_data* out_data);

/**
 * @brief Convert seconds to time (hh:mm:ss.ms).
 * @param input_seconds (in) Seconds.
 * @param time_string (out) Formatted string (hh:mm:ss.ms).
 * @return On success DEF_SUCCESS, on failure DEF_ERR_*.
 * @note Thread safe.
*/
uint32_t Util_convert_seconds_to_time(double input_seconds, Str_data* time_string);

/**
 * @brief Check free linear memory size.
 * @return Free linear memory size.
 * @note Thread safe.
*/
uint32_t Util_check_free_linear_space(void);

/**
 * @brief Check if specified core is available (can make a thread).
 * Always return false if util API is not initialized.
 * @return True if core is available, otherwise false.
 * @note Thread safe.
*/
bool Util_is_core_available(uint8_t core_id);

/** Util_init 时探测并冻结的可用核心数；进程内不变。未 init 前保底返回 4。 */
uint8_t Util_boot_cpu_core_count(void);

/**
 * @brief Sleep thread.
 * @param us (in) Time to sleep in us.
 * @note Thread safe.
*/
void Util_sleep(uint64_t us);

/**
 * @brief Compare values and return minimum value.
 * @param value_0 (in) Value to compare.
 * @param value_1 (in) Value to compare.
 * @return Minimum value.
 * @note Thread safe.
*/
int64_t Util_min(int64_t value_0, int64_t value_1);

/**
 * @brief Compare values and return maximum value.
 * @param value_0 (in) Value to compare.
 * @param value_1 (in) Value to compare.
 * @return Maximum value.
 * @note Thread safe.
*/
int64_t Util_max(int64_t value_0, int64_t value_1);

/**
 * @brief Compare double values and return minimum value.
 * @param value_0 (in) Value to compare.
 * @param value_1 (in) Value to compare.
 * @return Minimum value.
 * @note Thread safe.
*/
double Util_min_d(double value_0, double value_1);

/**
 * @brief Compare double values and return maximum value.
 * @param value_0 (in) Value to compare.
 * @param value_1 (in) Value to compare.
 * @return Maximum value.
 * @note Thread safe.
*/
double Util_max_d(double value_0, double value_1);

#endif //!defined(DEF_UTIL_H)
