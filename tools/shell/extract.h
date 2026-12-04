#ifndef NWR_EXTRACT_H
#define NWR_EXTRACT_H

#include <wchar.h>

/* Extract the NASCAR groups from a .bin/.cue/.iso disc image, a data1.cab
   file, or a directory containing data1.cab/data1.hdr/data2.cab into out_dir.
   Returns 1 on success, 0 on failure (writing a short message to err). */
int extract_nwr_disc(const wchar_t *src_path, const wchar_t *out_dir, wchar_t *err, int err_cap);

#endif
