/* SPDX-License-Identifier: MIT */
/* Small SKK-style Japanese input for st. No X11 here: tests/test-skk.py runs it on the host. */

enum { SKK_OFF, SKK_HIRAGANA, SKK_KATAKANA, SKK_WIDE };

/* Keys other than ASCII characters and control codes. */
enum { SKK_KEY_TOGGLE = 0x100, SKK_KEY_OTHER };

/*
 * Handle one key. Returns 1 if it was used, 0 if the caller must handle it as
 * usual. *out is text to send to the terminal first; it is valid until the next call.
 */
int skk_key(int key, const char **out);
/* Text to show at the cursor (UTF-8), or NULL. */
const char *skk_preedit(void);
int skk_mode(void);
