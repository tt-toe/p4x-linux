/* SPDX-License-Identifier: MIT */
/*
 * Small SKK-style Japanese input for st on CoreP4X (32 MiB RAM).
 *
 * Nothing of a dictionary stays in memory. The system dictionary is a sorted
 * file with a block index made by mkskkdict.py: a lookup reads the index and one
 * block. The user dictionary ($HOME/.skk-jisyo, UTF-8, latest word first) is
 * read for every lookup, so all terminals share what one of them learns.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "skk.h"

#define SYSTEM_DICT	"/usr/share/skk/SKK-JISYO.L.idx"
#define USER_DICT	".skk-jisyo"
#define USER_DICT_MAX	(256 * 1024)	/* the oldest words are dropped */
#define BLOCK_MAX	(256 * 1024)
#define HEAD_MAX	128

enum { DIRECT, HEAD, CAND };

typedef struct {
	char s[512];
} Str;

typedef struct {
	int state;
	int abbrev;		/* headword typed as ASCII after "/" */
	int okuric;		/* consonant of the okurigana, 0 = none */
	Str head, okuri;	/* always hiragana */
} Conv;

static int mode = SKK_OFF;
static char roma[8];
static Conv cv;
static struct {
	int on;
	Conv cv;
	Str text;
} reg;				/* word registration */

static char *pool[2];		/* dictionary lines that cand[] points into */
static char **cand;
static int ncand, curcand;

static Str out;

/* Romaji: a trailing consonant row is written as "k" + "かきくけこ". */
static const struct { const char *pre, *kana[5]; } rows[] = {
	{ "",   { "あ", "い", "う", "え", "お" } },
	{ "k",  { "か", "き", "く", "け", "こ" } },
	{ "s",  { "さ", "し", "す", "せ", "そ" } },
	{ "t",  { "た", "ち", "つ", "て", "と" } },
	{ "n",  { "な", "に", "ぬ", "ね", "の" } },
	{ "h",  { "は", "ひ", "ふ", "へ", "ほ" } },
	{ "m",  { "ま", "み", "む", "め", "も" } },
	{ "y",  { "や", "い", "ゆ", "いぇ", "よ" } },
	{ "r",  { "ら", "り", "る", "れ", "ろ" } },
	{ "w",  { "わ", "うぃ", "う", "うぇ", "を" } },
	{ "g",  { "が", "ぎ", "ぐ", "げ", "ご" } },
	{ "z",  { "ざ", "じ", "ず", "ぜ", "ぞ" } },
	{ "d",  { "だ", "ぢ", "づ", "で", "ど" } },
	{ "b",  { "ば", "び", "ぶ", "べ", "ぼ" } },
	{ "p",  { "ぱ", "ぴ", "ぷ", "ぺ", "ぽ" } },
	{ "f",  { "ふぁ", "ふぃ", "ふ", "ふぇ", "ふぉ" } },
	{ "v",  { "ゔぁ", "ゔぃ", "ゔ", "ゔぇ", "ゔぉ" } },
	{ "j",  { "じゃ", "じ", "じゅ", "じぇ", "じょ" } },
	{ "x",  { "ぁ", "ぃ", "ぅ", "ぇ", "ぉ" } },
	{ "ky", { "きゃ", "きぃ", "きゅ", "きぇ", "きょ" } },
	{ "sy", { "しゃ", "しぃ", "しゅ", "しぇ", "しょ" } },
	{ "sh", { "しゃ", "し", "しゅ", "しぇ", "しょ" } },
	{ "ty", { "ちゃ", "ちぃ", "ちゅ", "ちぇ", "ちょ" } },
	{ "ch", { "ちゃ", "ち", "ちゅ", "ちぇ", "ちょ" } },
	{ "cy", { "ちゃ", "ちぃ", "ちゅ", "ちぇ", "ちょ" } },
	{ "ts", { "つぁ", "つぃ", "つ", "つぇ", "つぉ" } },
	{ "th", { "てゃ", "てぃ", "てゅ", "てぇ", "てょ" } },
	{ "dh", { "でゃ", "でぃ", "でゅ", "でぇ", "でょ" } },
	{ "ny", { "にゃ", "にぃ", "にゅ", "にぇ", "にょ" } },
	{ "hy", { "ひゃ", "ひぃ", "ひゅ", "ひぇ", "ひょ" } },
	{ "my", { "みゃ", "みぃ", "みゅ", "みぇ", "みょ" } },
	{ "ry", { "りゃ", "りぃ", "りゅ", "りぇ", "りょ" } },
	{ "gy", { "ぎゃ", "ぎぃ", "ぎゅ", "ぎぇ", "ぎょ" } },
	{ "zy", { "じゃ", "じぃ", "じゅ", "じぇ", "じょ" } },
	{ "jy", { "じゃ", "じぃ", "じゅ", "じぇ", "じょ" } },
	{ "dy", { "ぢゃ", "ぢぃ", "ぢゅ", "ぢぇ", "ぢょ" } },
	{ "by", { "びゃ", "びぃ", "びゅ", "びぇ", "びょ" } },
	{ "py", { "ぴゃ", "ぴぃ", "ぴゅ", "ぴぇ", "ぴょ" } },
	{ "fy", { "ふゃ", "ふぃ", "ふゅ", "ふぇ", "ふょ" } },
	{ "xy", { "ゃ", "ぃ", "ゅ", "ぇ", "ょ" } },
};

static const struct { const char *roma, *kana; } others[] = {
	{ "nn", "ん" }, { "n'", "ん" }, { "xtu", "っ" }, { "xtsu", "っ" },
	{ "xwa", "ゎ" }, { "xka", "ゕ" }, { "xke", "ゖ" },
	{ "wyi", "ゐ" }, { "wye", "ゑ" },
	{ "-", "ー" }, { ",", "、" }, { ".", "。" }, { "[", "「" }, { "]", "」" },
	{ "!", "！" }, { "?", "？" }, { ":", "：" }, { ";", "；" },
	{ "z/", "・" }, { "z.", "…" }, { "z,", "‥" }, { "z-", "〜" },
	{ "z[", "『" }, { "z]", "』" }, { "z ", "　" },
	{ "zh", "←" }, { "zj", "↓" }, { "zk", "↑" }, { "zl", "→" },
};

static void
add(Str *d, const char *s)
{
	size_t n = strlen(d->s), l = strlen(s);

	/* Whole string or nothing: never cut a character in two. */
	if (n + l < sizeof(d->s))
		memcpy(d->s + n, s, l + 1);
}

static void
addc(Str *d, int c)
{
	char b[2] = { c, 0 };

	add(d, b);
}

/* Remove the last UTF-8 character. */
static int
chop(Str *d)
{
	size_t n = strlen(d->s);

	if (!n)
		return 0;
	while (--n && (d->s[n] & 0xc0) == 0x80)
		;
	d->s[n] = 0;
	return 1;
}

/* Append src, moved between hiragana and katakana (U+3041.. <-> U+30A1..). */
static void
addkana(Str *d, const char *src, int katakana)
{
	const unsigned char *p = (const unsigned char *)src;
	char b[4] = "";
	unsigned c;

	while (*p) {
		if (p[0] == 0xe3 && p[1] && p[2]) {
			c = 0x3000 | (p[1] & 0x3f) << 6 | (p[2] & 0x3f);
			if (katakana && c >= 0x3041 && c <= 0x3096)
				c += 0x60;
			else if (!katakana && c >= 0x30a1 && c <= 0x30f6)
				c -= 0x60;
			b[0] = 0xe0 | c >> 12;
			b[1] = 0x80 | (c >> 6 & 0x3f);
			b[2] = 0x80 | (c & 0x3f);
			add(d, b);
			p += 3;
		} else {
			addc(d, *p++);
		}
	}
}

static void
emit(const char *s)
{
	add(reg.on ? &reg.text : &out, s);
}

static void
emitkana(const char *s)
{
	Str k = { "" };

	addkana(&k, s, mode == SKK_KATAKANA);
	emit(k.s);
}

/* Kana for exactly s, or NULL. *prefix: s can still become something longer. */
static const char *
kanaof(const char *s, int *prefix)
{
	static const char vowels[] = "aiueo";
	const char *hit = NULL, *v;
	size_t i, n = strlen(s), l;

	*prefix = 0;
	for (i = 0; i < sizeof(rows) / sizeof(*rows); i++) {
		l = strlen(rows[i].pre);
		if (n <= l && n && !strncmp(rows[i].pre, s, n))
			*prefix = 1;
		if (n == l + 1 && !strncmp(rows[i].pre, s, l) && (v = strchr(vowels, s[l])))
			hit = rows[i].kana[v - vowels];
	}
	for (i = 0; i < sizeof(others) / sizeof(*others); i++) {
		if (!strcmp(others[i].roma, s))
			hit = others[i].kana;
		else if (!strncmp(others[i].roma, s, n))
			*prefix = 1;
	}
	return hit;
}

static void
kana(const char *s)
{
	if (cv.state != HEAD)
		emitkana(s);
	else if (cv.okuric)
		add(&cv.okuri, s);
	else if (strlen(cv.head.s) + strlen(s) < HEAD_MAX)
		add(&cv.head, s);
}

/* Finish a pending "n"; drop any other incomplete romaji. */
static void
flushroma(void)
{
	if (!strcmp(roma, "n"))
		kana("ん");
	roma[0] = 0;
}

static void
romaji(int c)
{
	const char *k;
	size_t n = strlen(roma);
	int prefix;

	roma[n] = c;
	roma[n + 1] = 0;
	k = kanaof(roma, &prefix);
	if (k) {
		roma[0] = 0;
		kana(k);
	} else if (!prefix) {
		roma[n] = 0;
		if (n == 1 && roma[0] == c && c >= 'a' && c <= 'z') {
			kana("っ");	/* the consonant stays pending */
		} else if (n) {
			flushroma();
			romaji(c);
		} else {
			char raw[2] = { c, 0 };

			roma[0] = 0;
			kana(raw);
		}
	}
}

/* ---- dictionaries ---- */

/* Read the first max bytes of a file, NUL-terminated. */
static char *
slurp(const char *path, size_t max)
{
	struct stat st;
	char *b = NULL;
	ssize_t r;
	size_t n = 0, size;
	int fd = open(path, O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return NULL;
	if (!fstat(fd, &st) && S_ISREG(st.st_mode)) {
		size = (size_t)st.st_size < max ? (size_t)st.st_size : max;
		if ((b = malloc(size + 1))) {
			while (n < size && (r = read(fd, b + n, size - n)) > 0)
				n += r;
			b[n] = 0;
		}
	}
	close(fd);
	return b;
}

/* Find the line "key /a/b/" in text. Returns a copy of "/a/b/". */
static char *
findline(const char *text, const char *key)
{
	const char *p, *e;
	size_t n = strlen(key);

	for (p = text; p && *p; p = e ? e + 1 : NULL) {
		e = strchr(p, '\n');
		if (!strncmp(p, key, n) && p[n] == ' ' && p[n + 1] == '/')
			return strndup(p + n + 1, e ? (size_t)(e - p) - n - 1 : strlen(p) - n - 1);
	}
	return NULL;
}

/*
 * System dictionary: "SKKIDX1 <index bytes>\n", then one "<offset> <first key>\n"
 * per block, a line "<file size>\n", and the entries sorted by byte value.
 */
static char *
syslookup(const char *key)
{
	const char *path = getenv("SKK_DICT");
	char first[32], *idx = NULL, *blk = NULL, *hit = NULL, *p, *k, *e;
	long ilen, off, from = -1, to = -1;
	ssize_t r;
	int fd = open(path ? path : SYSTEM_DICT, O_RDONLY | O_CLOEXEC);

	if (fd < 0)
		return NULL;
	if ((r = pread(fd, first, sizeof(first) - 1, 0)) <= 0)
		goto done;
	first[r] = 0;
	if (sscanf(first, "SKKIDX1 %ld\n", &ilen) != 1 || ilen <= 0 || ilen > BLOCK_MAX ||
	    !(p = strchr(first, '\n')))
		goto done;
	if (!(idx = malloc(ilen + 1)) || pread(fd, idx, ilen, p + 1 - first) != ilen)
		goto done;
	idx[ilen] = 0;
	for (p = idx; *p; p = e + 1) {
		if (!(e = strchr(p, '\n')))
			break;
		*e = 0;
		off = strtol(p, &k, 10);
		if (*k == ' ' && strcmp(k + 1, key) <= 0) {
			from = off;
		} else {
			to = off;
			break;
		}
	}
	if (from < 0 || to <= from || to - from > BLOCK_MAX)
		goto done;
	if ((blk = malloc(to - from + 1)) && pread(fd, blk, to - from, from) == to - from) {
		blk[to - from] = 0;
		hit = findline(blk, key);
	}
done:
	free(blk);
	free(idx);
	close(fd);
	return hit;
}

static int
userpath(char *b, size_t n, const char *suffix)
{
	const char *home = getenv("HOME");

	return home && (size_t)snprintf(b, n, "%s/" USER_DICT "%s", home, suffix) < n;
}

static void
dropcands(void)
{
	free(pool[0]);
	free(pool[1]);
	free(cand);
	pool[0] = pool[1] = NULL;
	cand = NULL;
	ncand = curcand = 0;
}

/* Add the candidates of "/a/b;note/[x/c/]/"; the line is cut up in place. */
static void
addcands(char *line)
{
	char *p, *e, *a, **n;
	int i, block = 0;

	for (p = line + 1; (e = strchr(p, '/')); p = e + 1) {
		*e = 0;
		if (*p == '[')
			block = 1;
		if (!block && *p != '(') {
			if ((a = strchr(p, ';')))
				*a = 0;
			for (i = 0; i < ncand && strcmp(cand[i], p); i++)
				;
			if (i == ncand && *p && strlen(p) < 200) {
				if (!(n = realloc(cand, (ncand + 1) * sizeof(*cand))))
					return;
				cand = n;
				cand[ncand++] = p;
			}
		}
		if (*p == ']')
			block = 0;
	}
}

static void
dictkey(const Conv *c, char *b, size_t n)
{
	char o[2] = { c->okuric, 0 };

	snprintf(b, n, "%s%s", c->head.s, o);
}

static int
lookup(void)
{
	char key[HEAD_MAX + 8], path[256], *text;

	dropcands();
	dictkey(&cv, key, sizeof(key));
	if (userpath(path, sizeof(path), "") && (text = slurp(path, USER_DICT_MAX))) {
		if ((pool[0] = findline(text, key)))
			addcands(pool[0]);
		free(text);
	}
	if ((pool[1] = syslookup(key)))
		addcands(pool[1]);
	return ncand;
}

/* Put word first in the user dictionary entry of c, and that entry first in the file. */
static void
learn(const Conv *c, const char *word)
{
	char key[HEAD_MAX + 8], path[256], tmp[256], *text, *old, *p, *e;
	size_t klen, wlen = strlen(word), left = USER_DICT_MAX;
	FILE *f;
	int ok;

	if (!wlen || strpbrk(word, "/;\n") || strchr("[](", *word))
		return;		/* not representable */
	dictkey(c, key, sizeof(key));
	klen = strlen(key);
	if (!klen || strpbrk(key, " /\n") || !userpath(path, sizeof(path), "") ||
	    !userpath(tmp, sizeof(tmp), ".new"))
		return;
	text = slurp(path, USER_DICT_MAX);
	old = text ? findline(text, key) : NULL;
	/* Already first of all: no need to write to the card. */
	if (old && !strncmp(text, key, klen) && text[klen] == ' ' &&
	    !strncmp(old + 1, word, wlen) && old[wlen + 1] == '/')
		goto done;
	if (!(f = fopen(tmp, "we")))
		goto done;
	fprintf(f, "%s /%s/", key, word);
	for (p = old ? old + 1 : NULL; p && (e = strchr(p, '/')); p = e + 1)
		if (e > p && !((size_t)(e - p) == wlen && !strncmp(p, word, wlen)))
			fprintf(f, "%.*s/", (int)(e - p), p);
	fputc('\n', f);
	left -= ftell(f);
	for (p = text; p && *p && (e = strchr(p, '\n')); p = e + 1) {
		if (!strncmp(p, key, klen) && p[klen] == ' ')
			continue;
		if ((size_t)(e + 1 - p) > left)
			break;
		left -= e + 1 - p;
		fwrite(p, 1, e + 1 - p, f);
	}
	ok = !ferror(f);
	if (fclose(f) == 0 && ok)
		rename(tmp, path);
	else
		unlink(tmp);
done:
	free(old);
	free(text);
}

/* ---- conversion ---- */

static void
clearconv(void)
{
	memset(&cv, 0, sizeof(cv));
	roma[0] = 0;
	dropcands();
}

/* Back from the candidates to the reading; the okurigana joins it. */
static void
backtohead(void)
{
	add(&cv.head, cv.okuri.s);
	cv.okuri.s[0] = 0;
	cv.okuric = 0;
	cv.state = HEAD;
	dropcands();
}

static void
convert(void)
{
	if (lookup()) {
		cv.state = CAND;
	} else if (!reg.on) {
		reg.on = 1;
		reg.cv = cv;
		reg.text.s[0] = 0;
		clearconv();
	} else {
		backtohead();	/* no registration inside a registration */
	}
}

static void
endreg(int save)
{
	Conv c = reg.cv;
	Str t = reg.text;

	clearconv();
	reg.on = 0;
	if (save && t.s[0]) {
		learn(&c, t.s);
		emit(t.s);
		emitkana(c.okuri.s);
	} else {
		cv = c;
		backtohead();
	}
}

static void
commit(void)
{
	Conv c;
	Str t = { "" };

	flushroma();
	if (cv.state == CAND) {
		c = cv;
		add(&t, cand[curcand]);
		learn(&c, t.s);
		emit(t.s);
		cv.state = DIRECT;
		emitkana(c.okuri.s);
	} else if (cv.state == HEAD) {
		cv.state = DIRECT;
		if (cv.abbrev) {
			emit(cv.head.s);
		} else {
			emitkana(cv.head.s);
			emitkana(cv.okuri.s);
		}
	}
	clearconv();
}

static int
wide(int c)
{
	char b[4] = { 0 };
	unsigned u = c == ' ' ? 0x3000 : 0xff00 + c - 0x20;

	b[0] = 0xe0 | u >> 12;
	b[1] = 0x80 | (u >> 6 & 0x3f);
	b[2] = 0x80 | (u & 0x3f);
	emit(b);
	return 1;
}

static int
directkey(int c)
{
	char s[2] = { c, 0 };

	switch (c) {
	case '\r':
		flushroma();
		if (reg.on) {
			endreg(1);
			return 1;
		}
		return 0;
	case 'G' - '@':
	case '\033':
		if (roma[0]) {
			roma[0] = 0;
			return 1;
		}
		if (reg.on) {
			endreg(0);
			return 1;
		}
		return 0;
	case '\b':
	case 0177:
		if (roma[0]) {
			roma[strlen(roma) - 1] = 0;
			return 1;
		}
		if (reg.on) {
			chop(&reg.text);
			return 1;
		}
		return 0;
	}
	if (c < ' ' || c > '~') {
		flushroma();
		return reg.on;
	}
	if (mode == SKK_OFF) {
		if (!reg.on)
			return 0;
		emit(s);
		return 1;
	}
	if (mode == SKK_WIDE)
		return wide(c);
	/* "zl", "z/" and so on come before the mode keys. */
	if (strcmp(roma, "z") || !strchr("l/", c)) {
		switch (c) {
		case 'l':
			flushroma();
			mode = SKK_OFF;
			return 1;
		case 'L':
			flushroma();
			mode = SKK_WIDE;
			return 1;
		case 'q':
			flushroma();
			mode = mode == SKK_HIRAGANA ? SKK_KATAKANA : SKK_HIRAGANA;
			return 1;
		case '/':
			flushroma();
			cv.state = HEAD;
			cv.abbrev = 1;
			return 1;
		}
	}
	if (c >= 'A' && c <= 'Z') {
		flushroma();
		cv.state = HEAD;
		if (c != 'Q')
			romaji(c - 'A' + 'a');
		return 1;
	}
	if (c == ' ' && strcmp(roma, "z")) {
		flushroma();
		emit(" ");
		return 1;
	}
	romaji(c);
	return 1;
}

static int
headkey(int c)
{
	int save;

	switch (c) {
	case '\r':
		commit();
		return 1;
	case 'G' - '@':
	case '\033':
		clearconv();
		return 1;
	case '\b':
	case 0177:
		if (roma[0])
			roma[strlen(roma) - 1] = 0;
		else if (cv.okuric && chop(&cv.okuri))
			;
		else if (cv.okuric)
			cv.okuric = 0;
		else if (!chop(&cv.head))
			clearconv();
		if (cv.okuric && !roma[0] && !cv.okuri.s[0])
			cv.okuric = 0;
		return 1;
	case ' ':
		flushroma();
		if (cv.head.s[0])
			convert();
		return 1;
	}
	if (c < ' ' || c > '~')
		return 1;
	if (cv.abbrev) {
		if (strlen(cv.head.s) < HEAD_MAX)
			addc(&cv.head, c);
		return 1;
	}
	if (c == 'q') {
		flushroma();
		save = mode;
		mode = mode == SKK_HIRAGANA ? SKK_KATAKANA : SKK_HIRAGANA;
		commit();
		mode = save;
		return 1;
	}
	if ((c == 'l' && strcmp(roma, "z")) || c == 'L') {
		commit();
		mode = c == 'l' ? SKK_OFF : SKK_WIDE;
		return 1;
	}
	if (c >= 'A' && c <= 'Z') {
		c += 'a' - 'A';
		if (roma[0] && !strchr("aiueo", c))
			flushroma();
		if (cv.head.s[0] && !cv.okuric)
			cv.okuric = roma[0] ? roma[0] : c;
	}
	romaji(c);
	if (cv.okuric && cv.okuri.s[0] && !roma[0])
		convert();
	return 1;
}

static int
candkey(int c)
{
	switch (c) {
	case ' ':
		if (++curcand < ncand)
			return 1;
		if (reg.on)
			curcand = 0;
		else {
			/* All refused: register a new word. */
			reg.on = 1;
			reg.cv = cv;
			reg.text.s[0] = 0;
			clearconv();
		}
		return 1;
	case 'x':
		if (curcand > 0)
			curcand--;
		else
			backtohead();
		return 1;
	case 'G' - '@':
	case '\033':
	case '\b':
	case 0177:
		backtohead();
		return 1;
	case '\r':
		commit();
		return 1;
	}
	if (c > '~')
		return 1;
	commit();
	return directkey(c);
}

int
skk_key(int c, const char **text)
{
	int used;

	out.s[0] = 0;
	*text = out.s;
	if (c == '\n' || c == SKK_KEY_TOGGLE) {
		if (cv.state != DIRECT && c == '\n') {
			commit();
			return 1;
		}
		commit();
		if (mode == SKK_OFF || (mode == SKK_WIDE && c == '\n'))
			mode = SKK_HIRAGANA;
		else if (c == SKK_KEY_TOGGLE)
			mode = SKK_OFF;
		return 1;
	}
	if (cv.state == HEAD)
		used = headkey(c);
	else if (cv.state == CAND)
		used = candkey(c);
	else
		used = directkey(c);
	return used;
}

const char *
skk_preedit(void)
{
	static Str s;
	char num[32];

	s.s[0] = 0;
	if (reg.on) {
		add(&s, "[登録 ");
		add(&s, reg.cv.head.s);
		if (reg.cv.okuric) {
			add(&s, "*");
			add(&s, reg.cv.okuri.s);
		}
		add(&s, "] ");
		add(&s, reg.text.s);
	}
	if (cv.state == CAND) {
		add(&s, "▼");
		add(&s, cand[curcand]);
		addkana(&s, cv.okuri.s, mode == SKK_KATAKANA);
		snprintf(num, sizeof(num), " %d/%d", curcand + 1, ncand);
		add(&s, num);
	} else if (cv.state == HEAD) {
		add(&s, "▽");
		if (cv.abbrev)
			add(&s, cv.head.s);
		else
			addkana(&s, cv.head.s, mode == SKK_KATAKANA);
		if (cv.okuric) {
			add(&s, "*");
			addkana(&s, cv.okuri.s, mode == SKK_KATAKANA);
		}
	}
	add(&s, roma);
	return s.s[0] ? s.s : NULL;
}

int
skk_mode(void)
{
	return mode;
}
