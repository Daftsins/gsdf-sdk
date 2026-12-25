#!/bin/sh
# Links this repo's two commit hooks into this clone's own hooks folder, then tries that git really runs them.
# Changes no file git knows, and none of git's settings.
set -eu
top="$(cd "$(dirname "$0")/.." && pwd -P)"
dir="$(cd "$top" && cd "$(git rev-parse --git-common-dir)" && pwd -P)/hooks"
hooks="pre-commit commit-msg"

for h in $hooks; do
  if { [ -e "$dir/$h" ] || [ -L "$dir/$h" ]; } && [ ! "$dir/$h" -ef "$top/hooks/$h" ]; then
    echo "stopped, nothing changed: there is another $h hook already, $dir/$h" >&2
    echo "Look at it. If this one replaces it, move it away and run this again." >&2
    exit 1
  fi
done
mkdir -p "$dir"
for h in $hooks; do
  # A relative link still holds when the folder of the repo is moved.
  if [ "$dir" = "$top/.git/hooks" ]; then ln -sf "../../hooks/$h" "$dir/$h"; else ln -sf "$top/hooks/$h" "$dir/$h"; fi
done

# A hooks folder set for all repos (core.hooksPath) is used instead of this clone's own, and has to go on to it.
try="$(mktemp -d)"
trap 'rm -rf "$try"' EXIT
git clone -q --shared "$top" "$try/clone" 2>/dev/null
rm -rf "$try/clone/.git/hooks"
mkdir "$try/clone/.git/hooks"
for h in $hooks; do
  printf '#!/bin/sh\n: > "%s/ran-%s"\n' "$try" "$h" > "$try/clone/.git/hooks/$h"
  chmod +x "$try/clone/.git/hooks/$h"
done
set -- -c user.name=try -c user.email=try@example.com -c commit.gpgsign=false
if path="$(git -C "$top" config core.hooksPath)"; then set -- "$@" -c "core.hooksPath=$path"; fi
git -C "$try/clone" "$@" commit -q --allow-empty -m "try the hooks" >/dev/null 2>&1 || true
bad=0
for h in $hooks; do
  if [ ! -e "$try/ran-$h" ]; then
    echo "git doesn't run this clone's $h: the hooks folder set for all repos (${path:-none set}) has to go on to .git/hooks/$h" >&2
    bad=1
  fi
done
[ "$bad" = 0 ] || exit 1

echo "a commit with a private name in it is stopped here now"
list="${GSDF_DENYLIST:-$HOME/.config/gsdf/denylist.txt}"
[ -r "$list" ] || echo "the list of private names is missing: until it is in $list, one name on each line, no commit goes through"
