#ifndef MYOS_LIBC_H
#define MYOS_LIBC_H

/* Basic types (already defined in include/stdint.h, but kept for completeness) */
typedef char int8_t;
typedef unsigned char uint8_t;
typedef short int16_t;
typedef unsigned short uint16_t;
typedef int int32_t;
typedef unsigned int uint32_t;
typedef long long int64_t;
typedef unsigned long long uint64_t;

/* Function prototypes for the minimal C library */
extern void* memset(void* dest, int c, size_t count);
extern void* memcpy(void* dest, const void* src, size_t count);
extern int strcmp(const char* s1, const char* s2);
extern char* strcpy(char* dest, const char* src);
extern size_t strlen(const char* s);
extern int putchar(int c);
extern int printf(const char* format, ...);
extern int puts(const char* s);
extern void exit(int code);
extern void* malloc(size_t size);
extern void free(void* ptr);
/* Simple file I/O stubs (return NULL/0 because real fs not yet integrated) */
extern void* fopen(const char* filename, const char* mode);
extern int fclose(void* f);
extern size_t fread(void* ptr, size_t size, size_t n, void* f);
extern size_t fwrite(const void* ptr, size_t size, size_t n, const void* f);
extern long ftell(void* f);
extern int fseek(void* f, long offset, int whence);
extern int feof(void* f);
extern int ferror(void* f);

/* Simple exit / halt */
#define EXIT(code) do { printf("Exit code %d\n", code); halt(); } while(0)

/* Simple halt – will be implemented in architecture-specific code */
extern void halt(void);

#endif /* MYOS_LIBC_H */