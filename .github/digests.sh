#!/bin/sh
# The browser runs must reproduce the native digests (CI's digests job): every "# ... digest ..." line of the native output
# NATIVE must be a line of each browser output that follows it, as tests/driver's --digests checks it.
#   sh .github/digests.sh NATIVE BROWSER...
# Exit 0 when every browser output prints every native digest (and the native output has at least one), else 1.
set -u
[ $# -ge 2 ] || { echo "usage: digests.sh NATIVE BROWSER..."; exit 2; }
native=$1; shift
[ -r "$native" ] || { echo "cannot read $native"; exit 1; }
status=0
for browser in "$@"; do
  [ -r "$browser" ] || { echo "cannot read $browser"; status=1; continue; }
  n=0; bad=0
  while IFS= read -r line; do
    case $line in
      "# "*digest*) ;;
      *) continue ;;
    esac
    n=$((n + 1))
    if ! grep -Fxq -- "$line" "$browser"; then
      bad=$((bad + 1))
      echo "$browser: not the native digest: $line"
    fi
  done < "$native"
  echo "# $browser: $n native digests, $((n - bad)) the same in the browser"
  if [ $bad -ne 0 ] || [ $n -eq 0 ]; then status=1; fi
done
exit $status
