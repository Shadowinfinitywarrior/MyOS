/* libc-style routines the vendored netsurf libraries need that the kernel
 * does not provide anywhere:
 *   abs/strtol/strtoul  libcss, libdom integer attribute parsing
 *   strdup             libcss_stylesheet_create (libcss/src/stylesheet.c:202)
 *   bsearch            libparserutils/src/charset/aliases.c:88 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../include/stdlib.h"
#include "../include/string.h"

int abs(int n)
{
	return n < 0 ? -n : n;
}

/* Minimal strtol/strtoul: used by libdom to read integer-valued HTML
 * attributes. No errno/overflow reporting, base 0/8/10/16 only (base 2 as a
 * bonus), and strtoul does not reject a leading minus as the standard
 * requires - the callers pass unsigned attribute values. */
static unsigned long nscompat_strtou(const char *nptr, char **endptr, int base)
{
	const char *s = nptr;
	unsigned long value = 0;

	while (*s == ' ' || (*s >= '\t' && *s <= '\r'))
		s++;

	if (*s == '+' || *s == '-')
		s++;

	if (base == 0) {
		if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
			base = 16;
			s += 2;
		} else if (s[0] == '0') {
			base = 8;
		} else {
			base = 10;
		}
	} else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
		s += 2;
	}

	for (; *s != '\0'; s++) {
		int digit;

		if (*s >= '0' && *s <= '9')
			digit = *s - '0';
		else if (*s >= 'a' && *s <= 'f')
			digit = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'F')
			digit = *s - 'A' + 10;
		else
			break;

		if (digit >= base)
			break;

		value = (value * base) + digit;
	}

	if (endptr != NULL)
		*endptr = (char *)(s == nptr ? nptr : s);

	return value;
}

long strtol(const char *nptr, char **endptr, int base)
{
	const char *s = nptr;
	bool negative = false;

	while (*s == ' ' || (*s >= '\t' && *s <= '\r'))
		s++;

	if (*s == '+' || *s == '-') {
		negative = (*s == '-');
		s++;
	}

	long value = (long)nscompat_strtou(s, endptr, base);
	if (endptr != NULL && *endptr == s)
		*endptr = (char *)nptr;

	return negative ? -value : value;
}

unsigned long strtoul(const char *nptr, char **endptr, int base)
{
	return nscompat_strtou(nptr, endptr, base);
}

char *strdup(const char *s)
{
	size_t len = strlen(s) + 1;
	char *copy = malloc(len);

	if (copy != NULL)
		memcpy(copy, s, len);
	return copy;
}

void *bsearch(const void *key, const void *base, size_t nmemb, size_t size,
              nscompat_cmp_t compar)
{
	while (nmemb > 0) {
		size_t mid = nmemb / 2;
		const void *item = (const char *)base + mid * size;
		int cmp = compar(key, item);

		if (cmp == 0)
			return (void *)item;
		if (cmp > 0) {
			base = (const char *)item + size;
			nmemb -= mid + 1;
		} else {
			nmemb = mid;
		}
	}

	return NULL;
}
