"""The keys that a RAM test image takes from the computer. No phone needed."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="openflip-keys-") as scratch:
    test = Path(scratch) / "keys"
    subprocess.run(["cc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror", "-I", root / "native/probe",
                    "-x", "c", "-", "-o", test], check=True, text=True, input=r"""
#include "remote-keys.h"
#undef NDEBUG
#include <assert.h>
int main(void)
{
    struct remote_keys r = {0};
    assert(!remote_keys_waiting(&r) && remote_keys_next(&r, 5) == HS_NONE);
    const char *wrong[] = { "OPENFLIP_KEYS", "OPENFLIP_KEYS ", "OPENFLIP_KEYS p", "OPENFLIP_KEYS dcd", "OPENFLIP_KEYS h",
                            "OPENFLIP_KEYS hd", "OPENFLIP_KEYS d d", "OPENFLIP_SCREEN 0",
                            "OPENFLIP_KEYS ddddddddddddddddddddddddddddddddd" };
    for (unsigned i = 0; i < sizeof wrong / sizeof *wrong; i++) assert(!remote_keys_take(&r, wrong[i], 0));
    assert(remote_keys_take(&r, "OPENFLIP_KEYS d_h5o", 1000));
    assert(!remote_keys_take(&r, "OPENFLIP_KEYS e", 1000));     // one after the other
    assert(remote_keys_next(&r, 1000) == HS_DOWN && remote_keys_next(&r, 1149) == HS_NONE);
    assert(remote_keys_next(&r, 1150) == HS_NONE && remote_keys_next(&r, 1849) == HS_NONE);
    assert(remote_keys_next(&r, 1850) == HS_DIGIT_5 && remote_keys_next(&r, 2299) == HS_NONE);
    assert(remote_keys_next(&r, 2300) == HS_HOLD_5 && remote_keys_waiting(&r));
    assert(remote_keys_next(&r, 2450) == HS_OK && !remote_keys_waiting(&r));
    assert(remote_keys_take(&r, "OPENFLIP_KEYS udlrob<>e+-CO09*#", 3000));
    enum handset_key all[] = { HS_UP, HS_DOWN, HS_LEFT, HS_RIGHT, HS_OK, HS_BACK, HS_LEFT_SOFT, HS_RIGHT_SOFT, HS_END,
                               HS_VOLUME_UP, HS_VOLUME_DOWN, HS_CLOSED, HS_OPENED, HS_DIGIT_0, HS_DIGIT_9, HS_STAR, HS_HASH };
    for (int i = 0; i < 17; i++) assert(remote_keys_next(&r, 3000 + i * REMOTE_KEY_MS) == all[i]);
    assert(!remote_keys_waiting(&r));
}
""")
    subprocess.run([test], check=True, timeout=5)
print("OPENFLIP_REMOTE_KEYS_OK")
