#ifndef BAREMETALHAL_AVR_FATFS_FFEXT_H
#define BAREMETALHAL_AVR_FATFS_FFEXT_H

#include "ff.h"

#ifdef __cplusplus
extern "C" {
#endif

// Gets the start cluster of a file or directory. Two entries with the same
// non-zero start cluster share one chain, as a rename cut short between its
// two directory writes leaves them.
// Params:
//   path   - the file or directory
//   sclust - receives the start cluster: 0 for an empty file
// Returns FR_OK, FR_NO_FILE if path doesn't exist, FR_INVALID_NAME for the
// volume root, FR_INVALID_PARAMETER for a null sclust or an exFAT volume, or
// another FatFs error.
FRESULT f_getclust(const TCHAR* path, DWORD* sclust);

#if !FF_FS_READONLY && FF_FS_MINIMIZE == 0
// Removes a file's or directory's entry and leaves its cluster chain
// allocated, for an entry that shares its chain with another: on any other
// entry, the chain is lost until a disk check. A directory needn't be empty,
// and its ".." entry isn't changed.
// Params:
//   path - the file or directory
// Returns FR_OK, FR_NO_FILE if path doesn't exist, FR_INVALID_NAME for the
// volume root, FR_DENIED for a read-only entry, FR_INVALID_PARAMETER on an
// exFAT volume, or another FatFs error.
FRESULT f_unlink_entry(const TCHAR* path);

#if defined(BAREMETALHAL_FF_TEST_HOOKS)
// Adds a second entry for a file's or directory's chain and keeps the first:
// the state a rename cut short between its two directory writes leaves. For
// tests only, since it makes a volume a disk check reports as cross-linked.
// Params:
//   path_old - the existing file or directory
//   path_new - the second entry, which mustn't exist
// Returns FR_OK, FR_EXIST if path_new exists (including path_old itself),
// or the errors f_rename() returns.
FRESULT f_link(const TCHAR* path_old, const TCHAR* path_new);
#endif
#endif

#ifdef __cplusplus
}
#endif

#endif
