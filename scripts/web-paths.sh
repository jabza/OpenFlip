# Source after preparing the exact revision. A different pin must never
# pick up cached headers or libraries from the previous browser build.
revision=$(<"$root/webkit/revision")
[[ $revision =~ ^[0-9a-f]{40}$ ]] || { echo 'Invalid ARM32 WebKit pin' >&2; exit 1; }
source_name=wpe-arm32-$revision
src="$work/webkit-src/$source_name"
profile="$src/arm32/profiles/msm8905.env"
if [[ ! -f $profile || ! -f $src/arm32/profiles/msm8905.cmake ]] ||
   [[ $(git -C "$src" rev-parse --verify HEAD) != "$revision" ]]; then
    echo 'Run make web-source with access to jabza/webkit-wpe-arm32 first.' >&2
    exit 1
fi
JSC_OUT=${JSC_OUT:-"$work/build/jsc-$revision"}
# JavaScriptCore interprets every exported JSC_* variable as a runtime flag.
export -n JSC_OUT
WPE_OUT=${WPE_OUT:-"$work/build/wpe-$revision"}
