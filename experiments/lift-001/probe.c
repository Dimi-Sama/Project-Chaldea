#include "adler32.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int nibble(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static int number(const char *text, uint32_t base, uint32_t *result)
{
    uint32_t value = 0;
    if (*text == '\0') return 0;
    while (*text != '\0') {
        int digit = nibble(*text++);
        if (digit < 0 || (uint32_t)digit >= base ||
            value > (UINT32_MAX - (uint32_t)digit) / base) return 0;
        value = value * base + (uint32_t)digit;
    }
    *result = value;
    return 1;
}

/* Probe input is bounded to 16 MiB per line; the checksum API is not.
 * Return 1 for a line, 0 for EOF, -1 for error. */
static int read_line(char **line, size_t *capacity)
{
    size_t length = 0;
    int value;
    while ((value = getchar()) != EOF && value != '\n') {
        if (length + 1 >= *capacity) {
            char *expanded;
            size_t next = *capacity == 0 ? 4096 : *capacity * 2;
            if (next > 16 * 1024 * 1024) return -1;
            expanded = (char *)realloc(*line, next);
            if (expanded == NULL) return -1;
            *line = expanded;
            *capacity = next;
        }
        (*line)[length++] = (char)value;
    }
    if (ferror(stdin)) return -1;
    if (value == EOF && length == 0) return 0;
    if (*capacity == 0) {
        *line = (char *)malloc(1);
        if (*line == NULL) return -1;
        *capacity = 1;
    }
    if (length != 0 && (*line)[length - 1] == '\r') --length;
    (*line)[length] = '\0';
    return 1;
}

/* 1 = value, 2 = modeled original fault, 0 = malformed request. */
static int evaluate(char *line, uint32_t *result)
{
    char *separator;
    uint32_t seed;
    if (strncmp(line, "null:", 5) == 0) {
        uint32_t length;
        separator = strchr(line + 5, ':');
        if (separator == NULL) return 0;
        *separator = '\0';
        if (!number(line + 5, 16, &seed) ||
            !number(separator + 1, 10, &length)) return 0;
        if (fgoac_lift001_adler32_checked(seed, NULL, length, result) ==
            FGOAC_LIFT001_WOULD_FAULT) return 2;
    } else {
        uint8_t *data;
        size_t length, index;
        separator = strchr(line, ':');
        if (separator == NULL) return 0;
        *separator++ = '\0';
        if (!number(line, 16, &seed)) return 0;
        length = strlen(separator);
        if ((length & 1) != 0 || length / 2 > UINT32_MAX) return 0;
        length /= 2;
        /* Empty updates deliberately use a valid non-null pointer. */
        data = (uint8_t *)malloc(length == 0 ? 1 : length);
        if (data == NULL) return 0;
        for (index = 0; index < length; ++index) {
            int high = nibble(separator[index * 2]);
            int low = nibble(separator[index * 2 + 1]);
            if (high < 0 || low < 0) {
                free(data);
                return 0;
            }
            data[index] = (uint8_t)((high << 4) | low);
        }
        fgoac_lift001_adler32_checked(seed, data, (uint32_t)length, result);
        free(data);
    }
    return 1;
}

/* stdin: hex_seed:hex_bytes, or null:hex_seed:decimal_length.
 * stdout: one eight-digit checksum, or would-fault classification per line. */
int main(void)
{
    char *line = NULL;
    size_t capacity = 0;
    int state;
    while ((state = read_line(&line, &capacity)) == 1) {
        uint32_t result;
        int outcome = evaluate(line, &result);
        if (!outcome) {
            fputs("invalid probe request\n", stderr);
            free(line);
            return 2;
        }
        if ((outcome == 2 ? puts("would-fault") :
             printf("%08" PRIx32 "\n", result)) < 0) {
            free(line);
            return 2;
        }
    }
    free(line);
    if (state < 0) {
        fputs("input read/allocation limit failure\n", stderr);
        return 2;
    }
    return 0;
}
