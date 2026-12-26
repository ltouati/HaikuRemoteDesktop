#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Local pre-push gate for HaikuRemoteDesktop (Desktop Sharing):
# checks diff size, security-sensitive paths, web/** exclusion, commit hygiene,
# static security/correctness traps, and optionally runs all C++ & JS unit tests.

set -euo pipefail

BASE="origin/main"
HEAD="HEAD"
ALLOW_OVERSIZE=0
RUN_TESTS=0

usage() {
	cat <<'EOF'
Usage: pr-preflight.sh [options]
  --base <ref>       Base branch/commit (default: origin/main)
  --head <ref>       Head branch/commit to audit (default: HEAD)
  --allow-oversize   Do not fail on more than 1000 changed lines
  --run-tests        Run all C++ (ASan+UBSan) and Node JS unit tests + JS syntax check
EOF
}

while [[ $# -gt 0 ]]; do
	case "$1" in
		--base) BASE="$2"; shift 2 ;;
		--head) HEAD="$2"; shift 2 ;;
		--allow-oversize) ALLOW_OVERSIZE=1; shift ;;
		--run-tests) RUN_TESTS=1; shift ;;
		-h|--help) usage; exit 0 ;;
		*) echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
	esac
done

python3 - "$BASE" "$HEAD" "$ALLOW_OVERSIZE" <<'PY'
import re, subprocess, sys

base, head = sys.argv[1], sys.argv[2]
allow_oversize = sys.argv[3] == "1"

def git(*args):
    return subprocess.check_output(["git", *args], text=True, errors="replace")

fails = []
warns = []

print(f"=== HaikuRemoteDesktop PR Preflight: {base}...{head} ===")

# 1. Diff size & web/** exclusion check
vendored_prefixes = ("src/UserlandServer/node_modules/", "build-hpkg/", "build/")
numstat = git("diff", "--numstat", f"{base}...{head}").strip().splitlines()
add_total = del_total = 0
changed_files = []
for line in numstat:
    parts = line.split("\t")
    if len(parts) < 3:
        continue
    a, d, path = parts[0], parts[1], parts[2]
    changed_files.append(path)
    if path.startswith("web/"):
        fails.append(f"Forbidden path touched (web/** rule): {path}")
    if a != "-" and d != "-" and not path.startswith(vendored_prefixes):
        add_total += int(a)
        del_total += int(d)

total_lines = add_total + del_total
print(f"[Size] {len(changed_files)} file(s), +{add_total}/-{del_total} ({total_lines} total lines)")
if total_lines > 1000:
    msg = f"Diff is {total_lines} lines (> 1,000-line guideline; consider splitting or pass --allow-oversize)"
    if allow_oversize:
        warns.append(msg)
    else:
        fails.append(msg)
elif total_lines > 400:
    warns.append(f"Diff is {total_lines} lines (> 400 routine guideline; ensure single logical change)")

# 2. Security-sensitive path detection
sensitive_files = (
    "src/UserlandServer/NetworkServer.cpp",
    "src/UserlandServer/NetworkServer.h",
    "src/UserlandServer/FileBrowserUtils.h",
    "src/UserlandServer/ClipboardImageUtils.h",
    "src/UserlandServer/Settings.cpp",
    "src/UserlandServer/VenusEncoder.cpp",
    "src/UserlandServer/index.html",
    "src/InputDriver/VirtualMouse.cpp",
    "Dockerfile",
)
sensitive_hits = [f for f in changed_files if f in sensitive_files or f.startswith("src/UserlandServer/handlers/")]
if sensitive_hits:
    print(f"[Security] Touches {len(sensitive_hits)} security-sensitive path(s): {', '.join(sensitive_hits[:6])}")
    warns.append("Touches security-sensitive path(s) -> run /security-reviewer checklist")

# 3. Commit hygiene
commits = git("rev-list", "--reverse", "--no-merges", f"{base}..{head}").strip().splitlines()
print(f"[Commits] Checking {len(commits)} commit(s)...")
ai_author_re = re.compile(r"\b(antigravity|claude|copilot|chatgpt|gemini|openai|anthropic)\b", re.I)

for sha in commits:
    short = sha[:10]
    subject = git("show", "-s", "--format=%s", sha).strip()
    author = git("show", "-s", "--format=%an <%ae>", sha).strip()
    if len(subject) > 72:
        warns.append(f"Commit {short}: subject is {len(subject)} chars (> 72 guideline): {subject!r}")
    if ai_author_re.search(author):
        fails.append(f"Commit {short}: AI tool name in Author: {author!r}")

# 4. Static traps on added lines in diff
diff_text = git("diff", "-U0", f"{base}...{head}")
cur_file = None
traps = [
    (re.compile(r"\b(strcpy|strcat|sprintf|gets)\s*\("), "Unbounded C string function (use strlcpy/snprintf)"),
    (re.compile(r"\binnerHTML\s*="), "Direct innerHTML assignment in JS (verify XSS safety or use textContent)"),
    (re.compile(r"\beval\s*\("), "Use of eval()"),
    (re.compile(r"vpx_codec_enc_config_set\s*\("), "Check vpx_codec_enc_config_set runs ONLY on capture thread"),
]
for line in diff_text.splitlines():
    if line.startswith("+++ b/"):
        cur_file = line[6:]
        continue
    if not line.startswith("+") or line.startswith("+++"):
        continue
    if cur_file and (cur_file.startswith("tests/") or cur_file.startswith(".agent/")):
        continue
    added = line[1:]
    for rx, msg in traps:
        if rx.search(added):
            warns.append(f"{cur_file}: {msg} -> `{added.strip()[:80]}`")

print("")
for w in warns:
    print(f"[WARN] {w}")
for f in fails:
    print(f"[FAIL] {f}")

if fails:
    print(f"\nPreflight FAILED ({len(fails)} failure(s), {len(warns)} warning(s))")
    sys.exit(1)
print(f"\nPreflight PASSED (0 failures, {len(warns)} warning(s))")
PY

if [[ "$RUN_TESTS" -eq 1 ]]; then
	echo "=== Running HaikuRemoteDesktop C++ (ASan+UBSan) & JS Unit Tests ==="
	g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
		-Isrc/UserlandServer tests/iteration1_unit_test.cpp -o /tmp/hrd_t1 && /tmp/hrd_t1 && rm -f /tmp/hrd_t1
	g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
		tests/cpu_opt_unit_test.cpp -o /tmp/hrd_t2 && /tmp/hrd_t2 && rm -f /tmp/hrd_t2
	g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
		tests/iteration2_unit_test.cpp -o /tmp/hrd_t3 && /tmp/hrd_t3 && rm -f /tmp/hrd_t3
	g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
		tests/iteration3_clipboard_test.cpp -o /tmp/hrd_t4 && /tmp/hrd_t4 && rm -f /tmp/hrd_t4
	g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
		-Isrc/UserlandServer tests/security_hardening_test.cpp -o /tmp/hrd_t5 && /tmp/hrd_t5 && rm -f /tmp/hrd_t5
	g++ -std=c++17 -O1 -g -fsanitize=address,undefined -Wall -Wextra -Werror \
		-Isrc/RenkuShell tests/renku_plugin_test.cpp -o /tmp/hrd_t6 && /tmp/hrd_t6 && rm -f /tmp/hrd_t6
	node -e 'JSON.parse(require("fs").readFileSync("src/RenkuShell/desktop-sharing.json","utf8")); console.log("[PASS] desktop-sharing.json valid");'

	node tests/test_client_modifiers.js
	node tests/test_client_layout.js
	node tests/test_client_webcodecs.js
	node tests/test_client_audio.js
	node tests/test_client_clipboard.js
	node tests/test_client_hardening.js
	node -e '
const fs = require("fs");
const html = fs.readFileSync("src/UserlandServer/index.html", "utf8");
const scripts = [...html.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g)]
    .map(m => m[1]).filter(s => s.trim().length > 0);
scripts.forEach((s) => { new Function(s); });
console.log("[PASS] index.html JS syntax");
'
fi
