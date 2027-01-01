#ifndef SYS_TYPES_H
#define SYS_TYPES_H

#include "stdint.h"
#include "stddef.h"

/* These types are already defined in types.h (included first via gui/rect.h)
 * We just ensure they're available for NetSurf libraries.
 * Do not redefine - use the types from types.h:
 *   mode_t = uint32_t
 *   pid_t = int32_t
 *   uid_t = uint32_t
 *   gid_t = uint32_t
 *   dev_t = int32_t
 *   off_t = int64_t
 *   ssize_t = int64_t
 *   time_t = int64_t
 *   ino_t = uint32_t
 *   nlink_t = int32_t
 *   blksize_t = int64_t
 *   blkcnt_t = int64_t
 */

typedef uint32_t mode_t;
typedef int32_t pid_t;
typedef uint32_t uid_t;
typedef uint32_t gid_t;
typedef int32_t dev_t;
typedef int64_t off_t;
typedef int64_t ssize_t;
typedef int64_t time_t;
typedef int64_t suseconds_t;
typedef uint32_t ino_t;
typedef int32_t nlink_t;
typedef int64_t blksize_t;
typedef int64_t blkcnt_t;

#endif