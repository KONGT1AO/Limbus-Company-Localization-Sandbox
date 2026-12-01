#ifndef MAPS_REDIRECTOR_H
#define MAPS_REDIRECTOR_H

#include <stddef.h>

int redirect_proc_file(const char *const pathname, const int flags, const int mode);
int redirect_proc_maps(const char *const pathname, const int flags, const int mode);
// Formats /proc fake counters for diagnostics dumps; never called from IO hooks.
int limbus_format_fake_proc_stats(char *buffer, size_t size);

#endif // MAPS_REDIRECTOR_H
