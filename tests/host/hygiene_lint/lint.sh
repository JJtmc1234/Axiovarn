#!/bin/sh
# SPDX-License-Identifier: MIT
# Hygiene lint (L05-W08, rule in CLAUDE.md): scripts never `rm -rf` a path they did not create and never default an output
# directory to a per-agent path. rg + awk only; reads files, writes NOTHING (output goes to stdout).
#   lint.sh                     scan every tracked shell script / Makefile (not tests/host/hygiene_lint/fixtures)
#   lint.sh --scan FILE...      scan exactly these files (used by the fixture self-test)
#   lint.sh --regen             rewrite allowlist.txt from the current tree (keeps status/owner/reason of matching keys;
#                               new hits become status NEW = FAIL until reviewed; fixed entries drop out)
#   lint.sh --all               like the default but ignore the allowlist (prints every hit)
# Classes:
#   A  `rm -r...` of a variable (shell or Makefile `$(VAR)`, incl. Makefile clean: targets) (or positional arg) that is not provably created by the script
#   B  per-agent default dir: ${AGENT_ID:-...} or any axiovarn/L<nn>-W<nn> path in a non-comment line (shell, Makefile AND *.py: python files get class B only)
#   T  script writes under /tmp (RAM-backed tmpfs here) unless the line is a guard/message (never|refuse|die|case ... patterns)
#   C  a `trap` whose command removes (-r) a variable that is not provably created by the script (same proof as A)
# "Provably created": assigned (every assignment in the file) from `mktemp`, from a value containing `$$` (unique name), or
# from a subpath of such a variable. Rejected on purpose: BUILD, BUILD_DIR, AX_TMP, OUT, $1..., ${X:-default}, loop vars.
# A token is accepted if its FIRST variable is provable (subpath of something we created) or its LAST variable is a provable
# unique name (a name we created inside any dir).
# Output lines: "HIT|WARN file:line class var-or-text status"; exit 1 on any NEW / EXPIRED hit. Env AXV_LINT_DISABLE=A|B|C switches a class off (used only by the mutation proof in run.sh).
# Allowlist: tests/host/hygiene_lint/allowlist.txt (keyed by path:class:hash of the matched line, see below).
set -u
unset GIT_DIR GIT_WORK_TREE GIT_INDEX_FILE      # never act on a repo chosen by the caller environment: the repo is the one this script lives in
here=$(cd "$(dirname "$0")" && pwd -P)
ROOT=$(cd "$here/../../.." && pwd -P)
cd "$ROOT" || exit 2
command -v rg >/dev/null 2>&1 || { echo "rg not installed"; exit 77; }
command -v awk >/dev/null 2>&1 || { echo "awk not installed"; exit 77; }
mode=repo; ignore_allow=0; regen=0
case "${1:-}" in
	--scan) mode=files; shift ;;
	--all) ignore_allow=1 ;;
	--regen) regen=1 ;;
	"") ;;
	*) echo "usage: lint.sh [--all | --regen | --scan FILE...]" >&2; exit 64 ;;
esac
if [ "$mode" = files ]; then
	files="$*"
else
	files=$( { git ls-files -- '*.sh' '*.bash' '*.py' '*.mk' '*.inc' 'Makefile' '*/Makefile' 'GNUmakefile' '*/GNUmakefile'
	           git ls-files | while read -r f; do [ -f "$f" ] && head -c 64 "$f" 2>/dev/null | rg -q '^#!\s*(/usr/bin/env\s+)?(/bin/|/usr/bin/)?(ba|da)?sh\b' && echo "$f"; done; } \
	         | sort -u | rg -v '^tests/host/hygiene_lint/(fixtures/|lint\.sh$)' )
fi
DIS=${AXV_LINT_DISABLE:-}
today=$(date +%F)
allow="$here/allowlist.txt"; [ "$ignore_allow" = 1 ] && allow=/dev/null
[ -f "$allow" ] || allow=/dev/null

hits=$(for f in $files; do
	[ -f "$f" ] || continue
	awk -v F="$f" -v DIS="$DIS" '
	function trim(s) { gsub(/^[ \t]+|[ \t]+$/, "", s); return s }
	function nz(x) { gsub(/[ \t]+/, " ", x); return trim(x) }
	function varsof(tok,   t, v, out) {        # list of variable names in a token, in order, space separated
		out = ""; t = tok
		while (match(t, /\$\{[0-9@*#]+\}|\$\{?[A-Za-z_][A-Za-z0-9_]*|\$\([A-Za-z_][A-Za-z0-9_]*\)|\$[0-9@*#]/)) {
			v = substr(t, RSTART, RLENGTH); t = substr(t, RSTART + RLENGTH)
			gsub(/[\$\{\}\(\)]/, "", v); out = out " " v
		}
		return trim(out)
	}
	BEGIN { curown = 0 }
	# quote state of x just BEFORE position n (n > length: end of line): 0 outside quotes, 1 inside, 2 uncertain (unterminated at the end).
	# backslash escapes the next char outside quotes and inside "..." (not inside single quotes); a quote of the other kind is literal;
	# $'...' honours backslash escapes. Backtick nesting is NOT tracked (known limit).
	function qpos(x, n,   i, c, sq, dq, ans) {
		sq = 0; dq = 0; ans = 0
		for (i = 1; i <= length(x); i++) {
			if (i == n) ans = (sq || dq) ? 1 : 0
			c = substr(x, i, 1)
			if (c == "\\" && !sq) { i++; continue }
			if (c == "$" && !sq && !dq && substr(x, i + 1, 1) == "\x27") {          # $'...' : escapes honoured
				i += 2
				while (i <= length(x) && substr(x, i, 1) != "\x27") { if (substr(x, i, 1) == "\\") i++; i++ }
				continue
			}
			if (c == "\x27" && !dq) sq = !sq
			else if (c == "\"" && !sq) dq = !dq
		}
		if (n > length(x)) ans = (sq || dq) ? 2 : 0
		return ans
	}
	function stripc(x,   i, c, p, sq, dq) {       # drop a trailing shell comment: an unquoted # that starts a word (not $# or ${#v}); uncertain quoting: keep the line
		if (qpos(x, length(x) + 1) == 2) return x
		sq = 0; dq = 0; p = ""
		for (i = 1; i <= length(x); i++) {
			c = substr(x, i, 1)
			if (c == "\\" && !sq) { i++; p = "x"; continue }
			if (c == "$" && !sq && !dq && substr(x, i + 1, 1) == "\x27") {
				i += 2
				while (i <= length(x) && substr(x, i, 1) != "\x27") { if (substr(x, i, 1) == "\\") i++; i++ }
				p = "x"; continue
			}
			if (c == "\x27" && !dq) sq = !sq
			else if (c == "\"" && !sq) dq = !dq
			else if (c == "#" && !sq && !dq && (i == 1 || p == " " || p == "\t" || p == ";" || p == "&" || p == "|" || p == "(")) return substr(x, 1, i - 1)
			p = c
		}
		return x
	}
	function cdscan(str,   t, tg, own) {              # track whether the current directory is one the script made ("cd $mktemp_var")
		t = str
		while (match(t, /(^|[;&|( \t])cd[ \t]+[^ \t;&|)]+/)) {
			tg = substr(t, RSTART, RLENGTH); t = substr(t, RSTART + RLENGTH)
			sub(/^[;&|( \t]*cd[ \t]+/, "", tg); gsub(/["\x27]/, "", tg)
			own = (tg ~ /\$/ && tg !~ /\$\(/ && badvars(tg) == "") ? 1 : 0
			curown = own
		}
	}
	function cmdcut(cmd,   out, i, c, depth) {         # command arguments up to a top-level semicolon, ampersand, pipe, close-paren, quote or newline; spaces inside $( ... ) become \001
		out = ""; depth = 0
		for (i = 1; i <= length(cmd); i++) {
			c = substr(cmd, i, 1)
			if (c == "(") depth++
			else if (c == ")") { if (depth == 0) break; depth-- }
			else if (depth == 0 && (c == ";" || c == "&" || c == "|" || c == "`" || c == "\x27" || c == "\n")) break
			if (depth > 0 && (c == " " || c == "\t")) c = "\001"
			out = out c
		}
		return out
	}
	function tailafter(tok,   i, c, depth) {           # text after the parenthesis that closes the leading $( of tok
		depth = 0
		for (i = 2; i <= length(tok); i++) { c = substr(tok, i, 1); if (c == "(") depth++; else if (c == ")") { depth--; if (depth == 0) return substr(tok, i + 1) } }
		return tok
	}
	function badvars(cut,   n, tk, k, tok, vs, nv, va, first, last, ok, bad, tl, vref, rest2, nm) {
		n = split(cut, tk, /[ \t]+/); bad = ""
		for (k = 1; k <= n; k++) {
			tok = tk[k]; if (tok == "" || tok == "--" || tok ~ /^-/) continue
			gsub(/["\x27]/, "", tok)
			if (match(tok, /^\$\{[A-Za-z_][A-Za-z0-9_]*:\?[^}]*\}/)) { nm = substr(tok, 3, index(tok, ":") - 3); tok = "${" nm "}" substr(tok, RLENGTH + 1) }   # ${v:?msg} aborts when v is empty: same as ${v}
			if (tok ~ /(^|\/)\.\.(\/|$)/) { bad = bad (bad == "" ? "" : ",") ".."; continue }
			if (tok ~ /^(\.|\.\/|\.\/\*|\*|\.\*|\.\/\.\*|\.\/\.)$/) { if (!curown) bad = bad (bad == "" ? "" : ",") "cwd"; continue }   # rm of the current directory: only after cd into a directory we made
			if (tok ~ /\$\{[A-Za-z_0-9]+(%|#|\/|:[0-9])/) { bad = bad (bad == "" ? "" : ",") "param-expansion"; continue }   # ${v%/*} ${v#x} ${v/a/b} ${v:1}: a different path than v
			if (tok !~ /\$/) continue                       # literal path: not a variable
			vs = varsof(tok); nv = split(vs, va, " ")
			first = va[1]; last = va[nv]; if (first == "") first = "?"      # $(cmd ...) / unparsable: never provable
			if (tok ~ /^\$\(mktemp/) { tl = tailafter(tok); if (tl == "" || tl ~ /^\//) continue; bad = bad (bad == "" ? "" : ",") "mktemp-suffix"; continue }
			ok = 0
			if (first ~ /^[0-9@*#]+$/ || first == "?") ok = 0
			else if (prov[first] && !loopv[first]) { ok = 1; vref = tok; if (match(tok, /^\$\{?[A-Za-z_][A-Za-z0-9_]*\}?/)) { rest2 = substr(tok, RLENGTH + 1); if (rest2 != "" && rest2 !~ /^\//) ok = 0 } else ok = 0 }   # owned var + glued suffix is a SIBLING path
			else if (uniq[last] && tok !~ /\/$/) ok = 1
			if (ok && isempty[first] && tok !~ /^\$\{?[A-Za-z_][A-Za-z0-9_]*\}?$/) ok = 0   # may be empty: only the bare variable is safe, not a subpath
			if (!ok) bad = bad (bad == "" ? "" : ",") first
		}
		return bad
	}
	function flagok(bad, fl,   n, a, k) {          # every non-mktemp assignment of the guarded variables must come BEFORE the flag is set
		n = split(bad, a, ","); for (k = 1; k <= n; k++) if (maxbad[a[k]] > flagseq[fl]) return 0
		return 1
	}
	{ line[NR] = $0 }
	END {
		# pass 1: assignments (shell  VAR=...  /  Makefile  VAR := ... = ?=)
		for (i = 1; i <= NR; i++) {
			s = line[i]
			if (s ~ /^[ \t]*#/) continue
			if (s ~ /(^|[;&| \t])mkdir[ \t]/) { ms = s; sub(/^.*mkdir[ \t]/, "", ms); while (match(ms, /\$\{?[A-Za-z_][A-Za-z0-9_]*/)) { mv = substr(ms, RSTART, RLENGTH); ms = substr(ms, RSTART + RLENGTH); gsub(/[\$\{]/, "", mv); mk[mv] = 1 } }
			# ownership flag idiom: FLAG=1 must directly follow a mktemp assignment (B=$(mktemp ...); own=1) EVERYWHERE it is set to 1
			prevname = ""; prevrhs = ""
			sx = s; while (match(sx, /=[ \t]+[A-Za-z_][A-Za-z0-9_]*=/)) sx = substr(sx, 1, RSTART) ";" substr(sx, RSTART + 1)   # `a= b= c=` are three empty assignments
			nseg = split(sx, seg, /;|&&|\|\|/)       # several assignments may share a line
			for (q = 1; q <= nseg; q++) {
				t0 = seg[q]; sub(/^[ \t]*((then|else|do|elif)[ \t]+|[{(][ \t]*)+/, "", t0)
				if (t0 ~ /^[ \t]*[A-Za-z_][A-Za-z0-9_]*=1[ \t]*$/) { fn = t0; gsub(/[ \t]|=1$/, "", fn); sq++; if (prevrhs ~ /mktemp/ && prevname != "") { okflag[fn] = 1; if (!(fn in flagseq)) flagseq[fn] = sq } else badflag[fn] = 1 }
				if (!(t0 ~ /^[ \t]*(export[ \t]+|local[ \t]+|readonly[ \t]+)?[A-Za-z_][A-Za-z0-9_]*[ \t]*(:=|\?=|\+=|=)/) && t0 !~ /^[ \t]*$/) { prevname = ""; prevrhs = "" }
				if (match(t0, /^[ \t]*(export[ \t]+|local[ \t]+|readonly[ \t]+)?[A-Za-z_][A-Za-z0-9_]*[ \t]*(:=|\?=|\+=|=)/)) {
					a = substr(t0, RSTART, RLENGTH); rhs = substr(t0, RSTART + RLENGTH)
					name = a; sub(/^[ \t]*(export[ \t]+|local[ \t]+|readonly[ \t]+)?/, "", name); sub(/[ \t]*(:=|\?=|\+=|=)$/, "", name)
					# idiom  B=$(mktemp ...); OWN=$B  on one line: OWN is the mktemp dir too (path-sensitive, the other branch never sets OWN to it)
					if (prevname != "" && prevrhs ~ /mktemp/ && rhs ~ ("^[ \t]*\"?\\$\\{?" prevname "\\}?\"?[ \t]*$")) rhs = "$(mktemp derived-from-" prevname ")"
					prevname = name; prevrhs = rhs
					sq++; if (rhs !~ /^[ \t]*["\x27]?(\$\(|`)[ \t]*mktemp[ \t]/) maxbad[name] = sq
					ass[name] = ass[name] "\n" rhs; nass[name]++
				}
			}
			# for-loop variables are never provable
			if (match(s, /(^|[;& \t])for[ \t]+[A-Za-z_][A-Za-z0-9_]*[ \t]+in/)) {
				n = substr(s, RSTART, RLENGTH); sub(/^.*for[ \t]+/, "", n); sub(/[ \t]+in$/, "", n); loopv[n] = 1; li = substr(s, RSTART + RLENGTH); sub(/;.*$/, "", li); sub(/[ \t]do([ \t].*)?$/, "", li); loopitems[n] = loopitems[n] " " li
			}
		}
		# fixpoint: a variable is provable if EVERY assignment is mktemp / has $$ / is rooted at a provable variable
		changed = 1
		while (changed) {
			changed = 0
			for (name in ass) {
				if (prov[name] || loopv[name]) continue
				nn = split(ass[name], rs, "\n"); ok = 1; cnt = 0
				for (k = 1; k <= nn; k++) {
					if (rs[k] == "" && k == 1) continue
					cnt++; r = trim(rs[k]); good = 0
					if (r == "" || r ~ /^(""|\x27\x27)[ \t]*$/) { good = 1; isempty[name] = 1 }   # empty: rm -rf "$V" is then a no-op (guarded) but "$V/x" would be /x
					else if (r ~ /^["\x27]?(\$\(|`)[ \t]*mktemp[ \t]/) good = 1
					else if (r ~ /\$\$/ && mk[name] && r !~ /^["\x27]?\$\{?[A-Za-z_]+:[-=]/) good = 1
					else if (match(r, /^["\x27]?\$\{?[A-Za-z_][A-Za-z0-9_]*\}?\/?/)) {
						rv = substr(r, RSTART, RLENGTH); gsub(/[\$\{\}"\x27\/]/, "", rv)
						if (prov[rv] && r !~ /:-|:=/) { good = 1; if (isempty[rv]) isempty[name] = 1 }
					}
					if (!good) ok = 0
				}
				if (ok && cnt > 0) { prov[name] = 1; changed = 1 }
			}
		}
		# a loop variable is provable (and possibly empty) when EVERY item of every `for V in ...` list is a provable variable
		for (lv in loopv) { ni = split(loopitems[lv], li2, /[ \t]+/); allp = 1; cnt2 = 0
			for (q2 = 1; q2 <= ni; q2++) { it = li2[q2]; if (it == "") continue; cnt2++; gsub(/["\x27]/, "", it); if (!match(it, /^\$\{?[A-Za-z_][A-Za-z0-9_]*\}?$/) || !prov[varsof(it)]) allp = 0 }
			if (allp && cnt2 > 0) { loopv[lv] = 0; prov[lv] = 1; isempty[lv] = 1 } }
		# provable unique NAMES (assigned from a value containing $$): safe as the last path component anywhere
		for (name in ass) { u = 1; nn = split(ass[name], rs, "\n"); c2 = 0
			for (k = 1; k <= nn; k++) { if (rs[k] == "" && k == 1) continue; c2++; if (rs[k] !~ /\$\$/ || rs[k] ~ /:-|:=/) u = 0 }
			if (u && c2 > 0 && !loopv[name] && mk[name]) uniq[name] = 1 }
		# pass 2: rm -r... and trap lines, agent defaults
		for (i = 1; i <= NR; i++) {
			s = line[i]
			if (s ~ /^[ \t]*#/) continue
			if (DIS !~ /B/) {
				if (s ~ /AGENT_ID/ || s ~ /\.cache\/axiovarn\/L[0-9][0-9]([-\/ "\x27]|$)/ || s ~ /\.cache\/axiovarn\/\$\{?AGENT/ || s ~ /:-L[0-9][0-9]-W[0-9][0-9]/ || s ~ /axiovarn\/L[0-9][0-9]-W[0-9][0-9]/ || s ~ /(^|[;& \t])(ID|AGENT|WID|WORKER|AGENT_NAME)=["\x27]?L[0-9][0-9]-W[0-9][0-9]/) {
					t = trim(s); if (length(t) > 90) t = substr(t, 1, 90)
					print F "\t" i "\tB\t" t "\t" nz(s)
				}
			}
			if (F ~ /\.py$/) continue            # python files: class B only
			sc = stripc(s); tred = 0; rr = sc; roff = 0
			while (match(rr, /(>>?|(^|[;&| \t])tee[ \t]+(-a[ \t]+)?)[ \t]*["\x27]?\/tmp(\/|[ \t"\x27;)]|$)/)) {
				qs = qpos(sc, roff + RSTART)
				if (qs != 1 || qpos(sc, length(sc) + 1) == 2) { tred = 1; break }          # outside quotes, or uncertain (fail-safe: flag)
				roff = roff + RSTART + RLENGTH - 1; rr = substr(rr, RSTART + RLENGTH)
			}
			s0 = sc; gsub(/"[^"\/]*[A-Za-z][ \t][^"]*\/tmp[^"]*"/, "\"MSG\"", s0)     # prose label such as check "no /tmp default" is text, not a path
			if (DIS !~ /T/ && (tred || s0 ~ /(^|[^A-Za-z0-9_.\/-])\/tmp(\/|[ \t"\x27;)]|$)/ && sc !~ /(never|guard|refus|reject|forbid|not under|die |error|echo|printf|usage)/ && sc !~ /case[ \t].* in[ \t]+["]?\/tmp/ && sc !~ /\/tmp[^ ]*\)[ \t]*(die|exit|return|echo)/ && sc !~ /^[ \t]*(\/tmp|"?\/tmp)[^ ]*\)/)) {
				t = trim(s); if (length(t) > 90) t = substr(t, 1, 90)
				print F "\t" i "\tT\t" t "\t" nz(s)
			}
			if (DIS !~ /A/ && s !~ /^[ \t]*#/) {
				if (s ~ /(^|[;&|(` \t])find[ \t]/ && (s ~ /[ \t]-delete([ \t;)]|$)/ || s ~ /-exec(dir)?[ \t]+(\/[a-z\/]*\/)?rm[ \t]/)) {
					cdscan(substr(s, 1, index(s, "find"))); fc = s; sub(/^.*find[ \t]+/, "", fc); nfc = split(fc, ft, /[ \t]+/); fp = ""
					for (q = 1; q <= nfc; q++) { if (ft[q] ~ /^[-(!]/) break; fp = fp " " ft[q] }
					fb = badvars(fp); if (fb != "") print F "\t" i "\tA\tfind:" fb "\t" nz(s)
				}
				if (s ~ /xargs[ \t]+([^|;&]*[ \t])?(\/[a-z\/]*\/)?rm[ \t]+-[-A-Za-z]*[rR]/) print F "\t" i "\tA\txargs-rm\t" nz(s)
				if (s ~ /rsync[ \t][^;&|]*--delete/) { rc = s; sub(/[ \t]*[;&|].*$/, "", rc); nrc = split(rc, rt, /[ \t]+/); rb = badvars(rt[nrc]); if (rb != "") print F "\t" i "\tA\trsync-delete:" rb "\t" nz(s) }
				if (s ~ /(^|[;& \t])RM[ \t]*[:?]?=[ \t]*["\x27]?(\/bin\/|\/usr\/bin\/)?rm[ \t]+-[-A-Za-z]*[rR]/ || s ~ /(^|[;& \t])alias[ \t]+rm=/) print F "\t" i "\tA\tRM-indirect\t" nz(s)
				if (s ~ /rmtree[ \t]*\(/) print F "\t" i "\tA\trmtree\t" nz(s)
			}
			rest = s; off = 0
			while (match(rest, /(^|[;&|(`\x27" \t\\])(\/usr\/bin\/|\/bin\/)?rm[ \t]+(-[-A-Za-z]*[rR][-A-Za-z]*|--recursive)([ \t]|$)/)) {
				m0 = RSTART; ml = RLENGTH            # cdscan/badvars use match(): keep our own copies
				cmd = substr(rest, m0 + ml); rest = cmd
				cdscan(substr(s, 1, off + m0)); off = off + m0 + ml - 1
				cls = (s ~ /(^|[ \t;&])trap[ \t]/) ? "C" : "A"
				if (DIS ~ cls) continue
				cut = cmd; gsub(/\$\(([A-Za-z_][A-Za-z0-9_]*)\)/, "${&}", cut); gsub(/\$\{\$\(/, "${", cut); gsub(/\)\}/, "}", cut); cut = cmdcut(cut)
				bad = badvars(cut)
				if (bad != "") { for (fl in okflag) if (!badflag[fl] && flagok(bad, fl) && s ~ ("\\[[ \t]+\"?\\$\\{?" fl "\\}?\"?[ \t]+=[ \t]+\"?1\"?[ \t]+\\]")) bad = "" }
				if (bad != "") print F "\t" i "\t" cls "\t" bad "\t" nz(s)
			}
			cdscan(s)
		}
	}' "$f"
done)

# Allowlist entries are keyed by  path:class:hash10  where hash10 = first 10 hex of sha1(normalized matched line text), NOT by line
# number: unrelated edits that shift lines do not matter. Identical lines in one file share one entry. Format:
#   path:class:hash10:status:owner:expires:reason[ ~line hint]   status KNOWN (real, pending fix) | SAFE (reviewed) | NEW (--regen, unreviewed)
# Policy: unlisted hit = FAIL; NEW entry = FAIL; KNOWN past expiry = FAIL; KNOWN hit = WARN; SAFE = ok.
#   A listed entry that matches no hit any more = WARN "FIXED: remove entry" (both KNOWN and SAFE; never a FAIL, so concurrent merges stay green).
W=$(mktemp -d "${TMPDIR:-${XDG_RUNTIME_DIR:-$HOME/.cache/axiovarn}}/hygiene-lint.XXXXXX") || exit 2
trap 'rm -rf -- "$W"' EXIT INT TERM       # W is our own mktemp dir
tab=$(printf '\t')
rg -v '^\s*(#|$)' "$allow" > "$W/allow" 2>/dev/null; : > "$W/matched"; : > "$W/out"; : > "$W/regen"
printf '%s\n' "$hits" | rg -v '^$' | while IFS=$tab read -r loc ln cls what text; do
	h=$(printf '%s' "$text" | sha1sum | cut -c1-10); key="$loc:$cls:$h"
	e=$(rg -F -m1 -e "$key:" "$W/allow" | head -n1)
	if [ -z "$e" ]; then
		echo "HIT $loc:$ln $cls $what NEW" >> "$W/out"
		echo "$key:NEW:unassigned:2026-12-31:unreviewed ~$ln" >> "$W/regen"; continue
	fi
	echo "$key" >> "$W/matched"
	status=$(echo "$e" | cut -d: -f4); owner=$(echo "$e" | cut -d: -f5); exp=$(echo "$e" | cut -d: -f6)
	echo "$e" | sed "s/ ~[0-9]*\$//; s/\$/ ~$ln/" >> "$W/regen"
	if [ "$status" = NEW ]; then echo "HIT $loc:$ln $cls $what NEW(unreviewed entry)" >> "$W/out"
	elif [ "$status" = KNOWN ] && [ "$exp" != "-" ] && [ "$exp" \< "$today" ]; then echo "HIT $loc:$ln $cls $what EXPIRED($owner,$exp)" >> "$W/out"
	elif [ "$status" = KNOWN ]; then echo "WARN $loc:$ln $cls $what KNOWN($owner, expires $exp)" >> "$W/out"
	else echo "HIT $loc:$ln $cls $what SAFE($owner)" >> "$W/out"; fi
done
cat "$W/out"
while IFS= read -r e; do
	key=$(echo "$e" | cut -d: -f1-3)
	[ "$mode" = files ] || rg -q -F -x -e "$key" "$W/matched" || echo "WARN $key FIXED: allowlist entry matches no hit; remove it (lint.sh --regen)"
done < "$W/allow"
if [ "$regen" = 1 ]; then
	# rewrite the allowlist from the current tree: keep status/owner/reason of matching keys, new hits become status NEW, fixed ones drop out
	{ rg '^\s*#' "$here/allowlist.txt" 2>/dev/null; sort -u "$W/regen"; } > "$W/new-allow" && cp "$W/new-allow" "$here/allowlist.txt"
	echo "regen: wrote $(sort -u "$W/regen" | wc -l) entries ($(rg -c ':NEW:' "$W/regen" || echo 0) NEW: review them: set status KNOWN/SAFE, owner, reason)"
fi
nnew=$(rg -c '^HIT .* (NEW|EXPIRED)' "$W/out" || true)
nwarn=$(rg -c '^WARN ' "$W/out" || true)
echo "lint: ${nnew:-0} failing, ${nwarn:-0} warnings (known-pending or fixed)"
[ "${nnew:-0}" = 0 ]
