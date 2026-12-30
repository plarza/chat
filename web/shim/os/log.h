#pragma once
#define OS_LOG_DEFAULT 0
#define os_log(to, format, line) ((void)fprintf(stderr, "%s\n", line))
