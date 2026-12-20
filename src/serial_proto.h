/*
 * serial_proto.h - Pure C17 tokenizer + formatter for the USB-serial command
 * protocol. NO Arduino / esp_* includes (host-testable).
 *
 * Grammar (newline-delimited ASCII, one line = one command):
 *   PING
 *   STATS
 *   WIFI_GET
 *   WIFI_SET "<ssid>" "<pass>"
 *   WIFI_SET_STATIC "<ssid>" "<pass>" <ip> <gw> <mask>
 *   WIFI_CLEAR
 *   REBOOT
 *   TOKEN_GET
 *   TOKEN_SET "<token>"
 *   UPDATE_CHECK
 *   UPDATE_NOW
 *   LIST_ROLLBACK
 *   AUTOUPD_GET
 *   AUTOUPD_SET <0|1> <interval_h>
 *   HOSTNAME_GET
 *   HOSTNAME_SET <label>
 *   DOH_GET
 *   DOH_SET <0|1> [url]
 *
 * Tokens are separated by one or more spaces/tabs. Tokens may be
 * double-quoted, in which case they may contain spaces and the escapes
 * \" and \\ (a backslash before any other character is a hard error).
 * Bare tokens may not contain spaces or quotes.
 */
#ifndef ESPHOLE_SERIAL_PROTO_H
#define ESPHOLE_SERIAL_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP_MAX_TOKENS 8
#define SP_MAX_TOKEN  96 /* max token bytes (decoded), incl. NUL */

/* Command verb ids. */
typedef enum {
    SP_CMD_UNKNOWN = 0,
    SP_CMD_PING,
    SP_CMD_STATS,
    SP_CMD_WIFI_GET,
    SP_CMD_WIFI_SET,
    SP_CMD_WIFI_SET_STATIC,
    SP_CMD_WIFI_CLEAR,
    SP_CMD_REBOOT,
    SP_CMD_TOKEN_GET,
    SP_CMD_TOKEN_SET,
    SP_CMD_UPDATE_CHECK,
    SP_CMD_UPDATE_NOW,
    SP_CMD_LIST_ROLLBACK,
    SP_CMD_AUTOUPD_GET,
    SP_CMD_AUTOUPD_SET,
    SP_CMD_HOSTNAME_GET,
    SP_CMD_HOSTNAME_SET,
    SP_CMD_DOH_GET,
    SP_CMD_DOH_SET,
} sp_cmd_id;

typedef enum {
    SP_OK = 0,
    SP_ERR_EMPTY = -1,        /* blank line (caller should ignore) */
    SP_ERR_TOO_MANY_TOKENS = -2,
    SP_ERR_TOKEN_TOO_LONG = -3,
    SP_ERR_UNTERMINATED_QUOTE = -4,
    SP_ERR_BAD_ESCAPE = -5,
    SP_ERR_UNEXPECTED_QUOTE = -6, /* quote inside a bare token, e.g. ab"cd" */
} sp_result;

/* A parsed line: verb id + decoded argument strings. */
typedef struct {
    sp_cmd_id id;
    char verb[32];          /* raw first token (for "ERR unknown_cmd <name>") */
    int argc;               /* number of argument tokens (excluding the verb) */
    char args[SP_MAX_TOKENS][SP_MAX_TOKEN];
} sp_line;

/*
 * Map a verb string to an id (case-sensitive, exact). Returns SP_CMD_UNKNOWN if
 * not recognised.
 */
sp_cmd_id sp_lookup_verb(const char *verb);

/*
 * Tokenize a line. `len` is the byte length WITHOUT the trailing newline (caller
 * strips \r\n). Fills *out. Returns SP_OK on success (verb may still be
 * SP_CMD_UNKNOWN), or a negative sp_result for malformed input (SP_ERR_EMPTY for
 * a blank line). On any error *out is zeroed.
 */
sp_result proto_parse(const char *line, size_t len, sp_line *out);

/*
 * Validate a dotted-quad IPv4 string ("a.b.c.d", each 0-255, no leading '+',
 * at most 3 digits per octet). Returns 1 if valid, 0 otherwise.
 */
int sp_valid_ipv4(const char *s);

/*
 * Format "<prefix> key=val key=val ..." into buf. `kv` is an array of
 * [key, value] pointer pairs, count `n`. Values are printed verbatim (callers
 * pre-format numbers / IPv4 strings). Quotes inside values are NOT escaped here;
 * for WIFI_GET the caller builds the ssid token with sp_quote().
 * Returns bytes written (excluding NUL), or 0 on overflow (buf zeroed).
 */
size_t proto_format_resp(char *buf, size_t cap, const char *prefix,
                         const char *const kv[][2], size_t n);

/*
 * Copy `in` into `out` with surrounding double quotes and backslash/quote
 * escaping suitable for re-parsing by proto_parse. Returns bytes written excl
 * NUL, or 0 on overflow.
 */
size_t sp_quote(char *out, size_t cap, const char *in);

/* 1 if `s` is a valid upload token (length 8..64), else 0. */
int sp_valid_token(const char *s);

#ifdef __cplusplus
}
#endif

#endif /* ESPHOLE_SERIAL_PROTO_H */
