#!/bin/sh
# Usage: ./verify.sh <latest ev-output commit>   Exit 0 = safe to use, anything else = rebuild from source.
D=$(cd "$(dirname "$0")" && pwd)
fail() { echo "REBUILD: $1"; exit 1; }
have=$(sed -n 's/^commit //p' "$D/BUILD_INFO")
[ -n "$1" ] || fail "no commit given to compare with"
[ "$have" = "$1" ] || fail "built from $have, latest is $1"
(cd "$D" && sha256sum --quiet -c SHA256SUMS) || fail "files are damaged"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
{ cat "$D/kat.txt"; echo "dump_result $T/kat.json"; } > "$T/kat.txt"
(cd "$T" && timeout 120 "$D/console_solver" -i kat.txt -r "$D/resources" > log 2>&1) || { tail -3 "$T/log"; fail "solver does not run here"; }
python3 -I - "$T/kat.json" <<'P' || fail "known-answer test gave a wrong result"
import json,sys
n=json.load(open(sys.argv[1]))['childrens']['CHECK'];s=n['strategy'];i=[k for k,a in enumerate(s['actions']) if a.startswith('BET')][0]
q=lambda n,f,i:[v[i] for h,v in n['strategy']['strategy'].items() if f(h[0]+h[2])]
aa=q(n,lambda r:r=='AA',i);qj=q(n,lambda r:r in('QJ','JQ'),i);f=n['childrens'][s['actions'][i]];c=q(f,lambda r:r=='KK',f['strategy']['actions'].index('CALL'))
m=lambda x:sum(x)/len(x);print(f'AA bets {m(aa):.0%} (100%), QJo bets {m(qj):.0%} (25%), KK calls {m(c):.0%} (50%)')
sys.exit(not(m(aa)>.97 and abs(m(qj)-.25)<.05 and abs(m(c)-.5)<.07))
P
echo "OK: $D/console_solver, built from $have"
