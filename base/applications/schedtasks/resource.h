#pragma once

#define IDI_TASKS           1
#define IDR_MENU            100
#define IDR_KEYS            101

#define IDD_WHEN            200
#define IDD_ADVANCED        201
#define IDD_PASSWORD        202
#define IDD_TASK            203
#define IDD_SCHEDULE        204
#define IDD_SETTINGS        205
#define IDD_WIZ_HELLO       210
#define IDD_WIZ_PROGRAM     211
#define IDD_WIZ_NAME        212
#define IDD_WIZ_WHEN        213
#define IDD_WIZ_USER        214
#define IDD_WIZ_DONE        215

/* Menu */
#define IDM_RUN             1001
#define IDM_END             1002
#define IDM_NEW             1003
#define IDM_DELETE          1004
#define IDM_RENAME          1005
#define IDM_PROPERTIES      1006
#define IDM_CLOSE           1007
#define IDM_REFRESH         1010
#define IDM_HIDDEN          1011
#define IDM_SERVICE         1020
#define IDM_PAUSE           1021
#define IDM_LOG             1022
#define IDM_ABOUT           1030
#define IDM_SELECT_ALL      1031

/* When */
#define IDC_TIME_LABEL      2001
#define IDC_TIME            2002
#define IDC_DATE_LABEL      2003
#define IDC_DATE            2004
#define IDC_EVERY_LABEL     2005
#define IDC_EVERY           2006
#define IDC_EVERY_SPIN      2007
#define IDC_EVERY_UNIT      2008
#define IDC_SUNDAY          2010    /* to 2016 */
#define IDC_BY_DAY          2020
#define IDC_DAY             2021
#define IDC_DAY_SPIN        2022
#define IDC_DAY_UNIT        2023
#define IDC_BY_WEEK         2024
#define IDC_WEEK            2025
#define IDC_WEEKDAY         2026
#define IDC_WEEK_UNIT       2027
#define IDC_JANUARY         2030    /* to 2041 */
#define IDC_MONTHS_LABEL    2042
#define IDC_IDLE_LABEL      2050
#define IDC_IDLE            2051
#define IDC_IDLE_SPIN       2052
#define IDC_IDLE_UNIT       2053
#define IDC_NOTHING         2060

/* Advanced */
#define IDC_START_DATE      2101
#define IDC_HAS_END         2102
#define IDC_END_DATE        2103
#define IDC_REPEAT          2104
#define IDC_REPEAT_EVERY    2105
#define IDC_REPEAT_SPIN     2106
#define IDC_REPEAT_UNIT     2107
#define IDC_FOREVER         2108
#define IDC_FOR             2109
#define IDC_FOR_HOURS       2110
#define IDC_FOR_HOURS_SPIN  2111
#define IDC_FOR_MINUTES     2112
#define IDC_FOR_MINUTES_SPIN 2113
#define IDC_STOP            2114

/* Password */
#define IDC_PASSWORD        2201
#define IDC_CONFIRM         2202

/* Task */
#define IDC_ICON            2301
#define IDC_NAME            2302
#define IDC_COMMAND         2303
#define IDC_BROWSE          2304
#define IDC_START_IN        2305
#define IDC_COMMENTS        2306
#define IDC_USER            2307
#define IDC_SET_PASSWORD    2308
#define IDC_SIGNED_IN       2309
#define IDC_ENABLED         2310

/* Schedule */
#define IDC_TEXT            2401
#define IDC_LIST            2402
#define IDC_NEW             2403
#define IDC_DELETE          2404
#define IDC_TYPE            2405
#define IDC_ADVANCED        2406
#define IDC_MULTIPLE        2407
#define IDC_PLACE           2408

/* Settings */
#define IDC_DELETE_AFTER    2501
#define IDC_LIMIT           2502
#define IDC_LIMIT_HOURS     2503
#define IDC_LIMIT_HOURS_SPIN 2504
#define IDC_LIMIT_MINUTES   2505
#define IDC_LIMIT_MINUTES_SPIN 2506
#define IDC_CATCH_UP        2507
#define IDC_ONLY_IDLE       2508
#define IDC_IDLE_WAIT       2509
#define IDC_IDLE_WAIT_SPIN  2510
#define IDC_IDLE_RETRY      2511
#define IDC_IDLE_RETRY_SPIN 2512
#define IDC_STOP_IDLE       2513
#define IDC_NO_BATTERY      2514
#define IDC_STOP_BATTERY    2515

/* Wizard */
#define IDC_PROGRAMS        2601
#define IDC_HEADING         2602
#define IDC_DAILY           2610    /* to 2615, in the order of g_Kinds */
#define IDC_ONLY_SIGNED_IN  2620
#define IDC_ALWAYS          2621
#define IDC_DONE_TEXT       2630
#define IDC_OPEN            2631
#define IDC_USER_LABEL      2632
#define IDC_PASSWORD_LABEL  2633
#define IDC_CONFIRM_LABEL   2634
