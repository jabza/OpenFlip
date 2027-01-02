#!/usr/bin/env bash
# Make the update signing key once. Run it on your own computer, in Linux or WSL.
# The private key goes into the GitHub environment "release", which only the
# release workflow on main may read. This script keeps no copy and prints none.
# Only the public certificate stays, for the phone and for Git.
set -euo pipefail
cd "$(dirname "$0")/.."
repo=jabza/OpenFlip
cert=board/nokia-beatles/update/update.crt
if [[ -e $cert && ${1:-} != --replace ]]; then
    echo "$cert exists. Phones that trust it cannot update to a release signed by another key." >&2
    echo "Use --replace only before the first install, or if GitHub's copy of the key is lost." >&2
    exit 1
fi
command -v openssl > /dev/null || { echo 'Install openssl first.' >&2; exit 1; }
gh auth status > /dev/null || { echo "Install GitHub's gh and run: gh auth login" >&2; exit 1; }
umask 077
dir=$(mktemp -d /dev/shm/openflip-key.XXXXXXXX)   # memory, never a disk
trap 'rm -rf "$dir"' EXIT
openssl req -x509 -newkey rsa:4096 -nodes -sha256 -days 10950 -subj '/CN=OpenFlip updates' \
    -addext 'basicConstraints=critical,CA:FALSE' -addext 'keyUsage=critical,digitalSignature' \
    -addext 'extendedKeyUsage=critical,codeSigning' -keyout "$dir/key" -out "$dir/crt" 2> /dev/null
gh api -X PUT "repos/$repo/environments/release" --silent --input - \
    <<< '{"deployment_branch_policy": {"protected_branches": false, "custom_branch_policies": true}}'
branches=$(gh api "repos/$repo/environments/release/deployment-branch-policies" --jq '.branch_policies[].name')
case $branches in
    main) ;;
    '') gh api -X POST "repos/$repo/environments/release/deployment-branch-policies" --silent -f name=main ;;
    *) echo "The release environment also allows: $branches. Remove these first." >&2; exit 1 ;;
esac
gh secret set OPENFLIP_UPDATE_KEY --repo "$repo" --env release < "$dir/key"
install -m 0644 "$dir/crt" "$cert"
echo "Stored the key in GitHub. Commit $cert:"
openssl x509 -in "$cert" -noout -subject -enddate -fingerprint -sha256
