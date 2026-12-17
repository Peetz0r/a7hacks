/* udate.h: the camera's clock as its driver shows it in /proc/udm/udate, parsed (udate.c). Shared by the helper
 * (native/helper: clock.c, osd.c, codepatch.c) and the SSH service (native/ssh/a7ssh/ntp.c); each reads the file
 * its own way and hands the text over. */
#ifndef UDATE_H
#define UDATE_H
/* the driver's text B: its local time as seconds since 1970 (local) in *T, its offset from UTC in minutes in *OFF
 * (UTC = T - OFF * 60): 1 ok, 0 unset / no data, -1 not what we know */
int udparse(const char *b, long long *t, int *off);
/* days since 1970-01-01 (years 1970..2099: every 4th a leap year) */
long udays70(int y, int m, int d);
#endif
