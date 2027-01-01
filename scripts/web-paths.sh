# Source after preparing the pinned engine. A new import gets fresh CMake caches.
source_name=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["source"])' \
    "$work/webkit-src/openflip-source.json")
src="$work/webkit-src/$source_name"
JSC_OUT=${JSC_OUT:-"$root/out/jsc-arm-${source_name##*-}"}
# JavaScriptCore interprets every exported JSC_* variable as a runtime flag.
export -n JSC_OUT
WPE_OUT=${WPE_OUT:-"$root/out/wpe-arm-${source_name##*-}"}
