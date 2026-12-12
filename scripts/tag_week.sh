#!/bin/sh
# Pose le tag de la semaine sur origin/main et le pousse.
#
# Un tag par semaine nomme un état de main qu'on peut recompiler : le film
# livré un mardi se rattache au tag de sa semaine, et `cutmachine --version`
# donne le commit exact. Le tag s'appelle AAAA-wSS (semaine ISO) et porte en
# message la version du projet et le commit.
#
#   scripts/tag_week.sh          # tag de la semaine en cours
#   scripts/tag_week.sh --dry    # dit ce qu'il ferait, sans rien poser
#
# Une semaine déjà taguée n'est pas retaguée : un tag publié ne bouge plus.

set -eu

dry=0
[ "${1:-}" = "--dry" ] && dry=1

repo_dir=$(cd "$(dirname "$0")/.." && pwd)
cd "$repo_dir"

git fetch --quiet origin main --tags
commit=$(git rev-parse origin/main)
short=$(git rev-parse --short origin/main)
week=$(date -u +%G-w%V)
version=$(sed -n 's/^project(CUTMACHINE VERSION \([0-9.]*\).*/\1/p' CMakeLists.txt)

if git rev-parse -q --verify "refs/tags/$week" >/dev/null; then
    echo "$week existe déjà, sur $(git rev-parse --short "$week^{commit}") : rien à faire."
    exit 0
fi

message="CUTMACHINE $version, main au $(date -u +%Y-%m-%d), commit $short"
if [ "$dry" -eq 1 ]; then
    echo "poserait $week sur $short : $message"
    exit 0
fi

git tag -a "$week" -m "$message" "$commit"
git push origin "refs/tags/$week"
echo "$week posé sur $short"
