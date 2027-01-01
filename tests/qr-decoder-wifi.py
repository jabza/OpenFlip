"""Host-only Wi-Fi QR fixtures. All names and phrases are synthetic."""
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
with tempfile.TemporaryDirectory(prefix="openflip-qr-wifi-") as tmp:
    test = Path(tmp) / "parse"
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Os", "-I",
                    root / "native", "-x", "c", "-", "-o", test], check=True, text=True,
                   input=r"""
#include "qr/wifi.h"
#include <stdio.h>

int main(void)
{
    unsigned char input[512];
    char name[33], password[64];
    memset(name, 0xff, sizeof name);
    memset(password, 0xff, sizeof password);
    size_t n = fread(input, 1, sizeof input, stdin);
    if (n < 97) return 2;
    bool ok = qr_wifi_parse(input + 97, n - 97, name, password);
    if (ok != !!input[0] || memcmp(name, input, 33) || memcmp(password, input + 33, 64))
        return 1;
    if (qr_wifi_parse(NULL, SIZE_MAX, name, password) || *name || *password) return 1;
    if (qr_wifi_parse(input, SIZE_MAX, name, password)) return 1;
    return 0;
}
""")

    def check(payload, name=b"", phrase=b""):
        # On rejection both buffers must be completely zeroed, including any
        # secret parsed before a bad field. The program never prints the data.
        record = name.ljust(33, b"\0") + phrase.ljust(64, b"\0") + payload
        result = subprocess.run([test], input=record, capture_output=True, timeout=3)
        assert result.returncode == 0 and not result.stdout and not result.stderr

    good = b"WIFI:T:WPA;S:test;P:12345678;;"
    check(good, b"test", b"12345678")
    for i in range(len(good) - 1):
        check(good[:i])
    # Layouts that real phones, routers and websites produce.
    check(good[:-1], b"test", b"12345678")
    for extra in (b"H:;", b"H:false;", b"R:1;", b"R:1;I:id;K:aGVs\\;bG8=;"):
        check(good[:-1] + extra + b";", b"test", b"12345678")
        check(good[:-1] + extra, b"test", b"12345678")
    # Some router labels add an admin password without a key.
    for tail in (b"Admin123", b"Admin123;", b"Admin123;;", b"a;b:c", b"x"):
        check(b"WIFI:S:test;T:WPA;P:12345678;" + tail, b"test", b"12345678")
        check(b"WIFI:S:test;P:12345678;" + tail)
    for mode in (b"SAE", b"WPA3", b"WPA/WPA2", b"WPA2/WPA3"):
        check(good.replace(b"WPA", mode), b"test", b"12345678")
    check(b"WIFI:T:WPA;S:a:b,c;P:12:34,56;;", b"a:b,c", b"12:34,56")
    check(rb"WIFI:T:WPA;S:test;P:1234567\;;", b"test", b"1234567;")
    check(rb"WIFI:T:WPA;S:test;P:1234567\\;;", b"test", b"1234567\\")
    check(rb"WIFI:T:WPA;S:test;P:12345678\;")
    for extra in (b"R:", b"R:\x00;", b"R:1", b"K:a\\"):
        check(good[:-1] + extra)
    check(b"WIFI:S:Test Network;H:false;P:1234#abc;T:WPA2;;", b"Test Network", b"1234#abc")
    check(rb'WIFI:P:ab\"cd\"#ef;T:WPA2-PSK;S:a\;b\\c\,d\:e;;', b"a;b\\c,d:e", b'ab"cd"#ef')
    check(b'WIFI:T:WPA-PSK;S:"ABCD";P:"12345678";;', b"ABCD", b"12345678")
    check(b"WIFI:T:WPA;S:" + b"a" * 32 + b";P:" + b"x" * 63 + b";;", b"a" * 32, b"x" * 63)
    check(b"WIFI:T:WPA;S:" + b"\\;" * 32 + b";P:" + b"\\:" * 63 + b";;", b";" * 32, b":" * 63)
    for key in (b"T:WPA;", b"S:test;", b"P:12345678;", b"H:false;H:false;", b"H:true;",
                b"E:TTLS;", b"PH2:MSCHAPV2;", b"A:name;", b"X:extra;", b"p:12345678;", b";"):
        check(good[:-1] + key + b";")
    for mode in (b"WEP", b"WPA2-EAP", b"nopass", b"wpa", b"WPA2 ", b""):
        check(good.replace(b"WPA", mode))
    for value in (b"", b"   ", b"a" * 33, b"x\x00x", b"x\n", b"\x1b", b"\x7f", b"\x80",
                  b"a;S:b", b"xy\\", b"bad\\q", b'a"b', b'"unclosed', b'"a"x'):
        check(good.replace(b"test", value))
    for value in (b"", b"1234567", b"p" * 64, b"bad\x00pass", b"bad\rpass", b"bad\xffpass",
                  rb'a\"#unsafe', rb'12345678\"#', rb'1234\q5678'):
        check(good.replace(b"12345678", value))
    for payload in (good + b";", good + b"\x00", good + good, b"x" + good, good + b"x" * 240,
                    good[:-2], good[:-1] + b"E:TTLS;admin", good[:-1] + b"H:true;admin",
                    good.replace(b"S:test;", b""), good.replace(b"P:12345678;", b""),
                    good.replace(b"T:WPA;", b""), b"WIFI:;;"):
        check(payload)
print("OPENFLIP_QR_WIFI_OK")
