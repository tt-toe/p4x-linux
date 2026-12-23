#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host tests for the SKK input in st (src/package/st/skk.c, mkskkdict.py)."""

from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
ST = ROOT / "src" / "package" / "st"

HARNESS = r"""
#include <stdio.h>
#include "skk.h"
/* Keys from stdin; output: sent text, "<key>" for keys passed on, then the preedit. */
int main(void)
{
	const char *out, *p;
	int c;

	while ((c = getchar()) != EOF) {
		if (c == 1)
			c = SKK_KEY_TOGGLE;
		else if (c == 2)
			c = SKK_KEY_OTHER;
		int used = skk_key(c, &out);
		fputs(out, stdout);
		if (!used) {
			if (c >= ' ' && c <= '~')
				putchar(c);
			else
				printf("<%x>", c);
		}
	}
	p = skk_preedit();
	printf("|%s|%d", p ? p : "", skk_mode());
	return 0;
}
"""

DICT = """;; okuri-ari entries.
かk /書/欠;note/掛/
いt /行/言/
;; okuri-nasi entries.
かんじ /漢字/感じ;feeling/幹事/
にほん /日本/二本/
だい# /第#/
smile /(concat "\\057")/〒/
あ /亜/
""".encode()

J, TOG, OTHER, G, BS, CR, ESC = "\n", "\1", "\2", "\7", "\b", "\r", "\33"

# (name, keys, expected output)
CASES = [
    ("off passes everything", "ls -l" + CR, "ls -l<d>||0"),
    ("hiragana", J + "nihongo", "にほんご||1"),
    ("toggle on and off", TOG + "a" + TOG + "a", "あa||0"),
    ("n rules", J + "kannji kan'i konnna kinnyuu", "かんじ かんい こんな きんゆう||1"),
    ("n before consonant", J + "kanpai", "かんぱい||1"),
    ("double consonant", J + "gakkoudatta", "がっこうだった||1"),
    ("youon", J + "kyoushaxtuxya", "きょうしゃっゃ||1"),
    ("punctuation", J + "a-,.[]z/", "あー、。「」・||1"),
    ("z arrows beat l", J + "zhzjzkzl", "←↓↑→||1"),
    ("digits", J + "2026", "2026||1"),
    ("katakana", J + "qterebi", "テレビ||2"),
    ("vu", J + "qvu", "ヴ||2"),
    ("wide latin", J + "LAb 1", "Ａｂ　１||3"),
    ("wide back", J + "La" + J + "a", "ａあ||1"),
    ("l is latin", J + "alls", "あls||0"),
    ("pending romaji", J + "ky", "|ky|1"),
    ("backspace romaji", J + "ky" + BS + "a", "か||1"),
    ("backspace passes", J + BS, "<8>||1"),
    ("other key passes", J + "ka" + OTHER, "か<101>||1"),
    ("enter passes", J + "kan" + CR, "かん<d>||1"),
    ("head shown", J + "Kan", "|▽かn|1"),
    ("candidates", J + "Kanji ", "|▼漢字 1/3|1"),
    ("next and commit", J + "Kanji  " + CR, "感じ||1"),
    ("previous", J + "Kanji  x" + J, "漢字||1"),
    ("previous to head", J + "Kanji x", "|▽かんじ|1"),
    ("typing commits", J + "Kanji desu", "漢字です||1"),
    ("next word commits", J + "Kanji Nihon ", "漢字|▼日本 1/2|1"),
    ("commit then l", J + "Kanji l", "漢字||0"),
    ("final n converts", J + "Nihon" + " " + CR, "日本||1"),
    ("okurigana", J + "KaKu", "|▼書く 1/3|1"),
    ("okurigana commit", J + "KaKu" + CR, "書く||1"),
    ("okurigana late shift", J + "KakU" + CR, "書く||1"),
    ("okurigana sokuon", J + "ItTta" + CR, "行った||1"),
    ("okurigana pending", J + "KaK", "|▽か*k|1"),
    ("okurigana cancel", J + "KaKu" + G, "|▽かく|1"),
    ("annotation dropped", J + "KaKu " + CR, "欠く||1"),
    ("katakana by q", J + "Terebiq", "テレビ||1"),
    ("head commit", J + "Kanji" + CR, "かんじ||1"),
    ("head l", J + "Kanl", "かん||0"),
    ("head cancel", J + "Kanji" + ESC, "||1"),
    ("head backspace", J + "Kanji" + BS * 4, "||1"),
    ("abbrev", J + "/smile " + CR, "〒||1"),
    ("abbrev commit", J + "/abc" + CR, "abc||1"),
    ("numeric entry dropped", J + "Dai ", "|[登録 だい] |1"),
    ("registration", J + "Foo" + G + "Fuga ", "|[登録 ふが] |1"),
    ("register", J + "Fuga kakiku" + CR, "かきく||1"),
    ("register nested conversion", J + "Fuga Kanji " + CR + CR, "漢字||1"),
    ("register latin", J + "Fuga lab" + CR, "ab||0"),
    ("register okurigana", J + "FuGuqa" + CR, "アグ||2"),
    ("register cancel", J + "Fuga ka" + G, "|▽ふが|1"),
    ("register empty", J + "Fuga " + CR, "|▽ふが|1"),
    ("register backspace", J + "Fuga kaki" + BS + CR, "か||1"),
    ("past the last candidate", J + "Kanji    ", "|[登録 かんじ] |1"),
    ("register edits stay inside", J + "Fuga " + OTHER + BS, "|[登録 ふが] |1"),
]


def main() -> None:
    cc = shutil.which("cc") or shutil.which("gcc")
    if not cc:
        sys.exit("no host C compiler")
    failed = 0
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        (tmp / "main.c").write_text(HARNESS)
        (tmp / "dict").write_bytes(DICT)
        exe, idx = tmp / "skk", tmp / "dict.idx"
        mk = [sys.executable, str(ST / "mkskkdict.py")]
        subprocess.run(mk + [str(tmp / "dict"), str(idx)], check=True)
        subprocess.run(
            [cc, "-std=c99", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Wno-misleading-indentation",
             "-Werror", "-g", "-fsanitize=address,undefined", "-fno-sanitize-recover",
             "-I", str(ST), str(ST / "skk.c"), str(tmp / "main.c"), "-o", str(exe)], check=True)

        def run(keys: bytes | str, home: Path, dic: Path = idx) -> str:
            data = keys if isinstance(keys, bytes) else keys.encode()
            r = subprocess.run([str(exe)], input=data, stdout=subprocess.PIPE, check=True,
                               env={"HOME": str(home), "SKK_DICT": str(dic),
                                    "ASAN_OPTIONS": "detect_leaks=0"})
            return r.stdout.decode()

        def check(name: str, got: str, want: str) -> None:
            nonlocal failed
            if got != want:
                failed += 1
                print(f"FAIL {name}: got {got!r}, want {want!r}")

        for n, (name, keys, want) in enumerate(CASES):
            home = tmp / f"home{n}"
            home.mkdir()
            check(name, run(keys, home), want)

        # Learning: the chosen word comes first in later processes.
        home = tmp / "learn"
        home.mkdir()
        user = home / ".skk-jisyo"
        run(J + "Kanji  " + CR, home)
        check("learned order", run(J + "Kanji ", home), "|▼感じ 1/3|1")
        run(J + "KaKu  " + CR, home)
        run(J + "Fuga Fuji" + CR + CR, home)
        check("registered word", run(J + "Fuga " + CR, home), "ふじ||1")
        check("user file", user.read_text(), "ふが /ふじ/\nかk /掛/\nかんじ /感じ/\n")
        run(J + "Kanji x" + "" + ESC, home)
        run(J + "Kanji  " + CR, home)
        check("user file order", user.read_text().split("\n")[0], "かんじ /漢字/感じ/")
        before = user.stat().st_mtime_ns
        run(J + "Kanji " + CR, home)
        check("no write if first", str(user.stat().st_mtime_ns), str(before))
        run(J + "Slash la/b" + CR, home)
        check("slash not stored", str("すぁsh" in user.read_text() or "a/b" in user.read_text()), "False")
        check("no dictionary", run(J + "Nihon ", tmp / "none", tmp / "none"), "|[登録 にほん] |1")
        # The oldest words go when the file is full.
        big = "".join(f"よみ{i} /語{i}/\n" for i in range(20000))
        user.write_text(big)
        run(J + "Kanji " + CR, home)
        t2 = user.read_text()
        check("size limit", str(len(t2.encode()) <= 262144 and t2.startswith("かんじ /漢字/")
                                and t2.endswith("/\n")), "True")
        # Any bytes, and very long input: the sanitizers must stay quiet.
        run(bytes((i * 7919 + i // 251) % 256 for i in range(200000)), home)
        run(J + "K" + "a" * 5000 + " " + "a" * 5000 + CR, home)

        full = os.environ.get("SKK_JISYO_L")
        if full:
            (tmp / "L").write_text(Path(full).read_bytes().decode("euc_jis_2004"))
            subprocess.run(mk + [str(tmp / "L"), str(tmp / "L.idx")], check=True)
            home = tmp / "full"
            home.mkdir()
            data = (tmp / "L.idx").read_bytes()
            head = data.index(b"\n") + 1
            body = data[head + int(data.split(b"\n", 1)[0].split()[1]):]
            lines = body.decode().splitlines()
            tried = 0
            for line in lines[:: len(lines) // 400] + [lines[0], lines[-1]]:
                key, rest = line.split(" /", 1)
                if key.isascii() and key.isprintable():
                    got = run(J + "/" + key + " ", home, tmp / "L.idx")
                    tried += 1
                    check(key, got.split(" ")[0], "|▼" + rest.split("/")[0].split(" ")[0])
            for keys, want in (("Nihongo", "日本語"), ("Toukyou", "東京"), ("OoKii", "大きい")):
                got = run(J + keys + (J if keys == "OoKii" else " " + CR), home, tmp / "L.idx")
                check(keys, got, want + "||1")
            print(f"full dictionary: {len(lines)} entries, {tried} looked up")
    if failed:
        sys.exit(f"{failed} failed")
    print(f"PASS: SKK input, {len(CASES)} key sequences and user dictionary")


if __name__ == "__main__":
    main()
