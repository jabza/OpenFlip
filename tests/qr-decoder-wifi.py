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

int main(int argc, char **argv)
{
    unsigned char input[2048];
    char name[33], password[64];
    memset(name, 0xff, sizeof name);
    memset(password, 0xff, sizeof password);
    size_t n = fread(input, 1, sizeof input, stdin);
    if (n < 97) return 2;
    // The reason is the last byte of the name buffer, which a name never fills.
    unsigned char reason = input[32];
    input[32] = 0;
    (void)argv;
    if (qr_wifi_read_for(argc > 1, input + 97, n - 97, name, password) != reason || memcmp(name, input, 33) || memcmp(password, input + 33, 64))
        return 1;
    if (qr_wifi_parse(NULL, SIZE_MAX, name, password) || *name || *password) return 1;
    if (qr_wifi_parse(input, SIZE_MAX, name, password)) return 1;
    return 0;
}
""")

    OK, OTHER, TYPE, HIDDEN, NAME, PASSWORD = range(6)

    def run(payload, name, phrase, reason, *how):
        # On refusal both buffers must be completely zeroed, including any
        # secret parsed before a bad field. The program never prints the data.
        record = name.ljust(32, b"\0") + bytes([reason]) + phrase.ljust(64, b"\0") + payload
        result = subprocess.run([test, *how], input=record, capture_output=True, timeout=3)
        assert result.returncode == 0 and not result.stdout and not result.stderr, payload

    def check(payload, name=b"test", phrase=b"12345678"):
        run(payload, name, phrase, OK)

    def refuse(payload, reason):
        run(payload, b"", b"", reason)

    good = b"WIFI:T:WPA;S:test;P:12345678;;"
    check(good)
    # Layouts that phones, routers and websites produce.
    for payload in (good[:-1], good[:-2], good + b";", good + b"\r\n", good + b"\0", b" \n" + good,
                    b"\xef\xbb\xbf" + good, good + good, good.replace(b"WIFI", b"wifi"),
                    good.replace(b"T:WPA;", b""), good.replace(b"T:", b"t:"),
                    b"WIFI:S:test;P:12345678", b"WIFI:P:12345678;S:test;T:WPA2;;",
                    b"WIFI:\nT:WPA;\n S:test;\n P:12345678;\n;", b"WIFI:;T:WPA;;S:test;P:12345678;;",
                    b'WIFI:T:WPA;S:"test";P:"12345678";;'):
        check(payload)
    for extra in (b"H:;", b"H:false;", b"H:0;", b"R:1;", b"R:1;I:id;K:aGVs\\;bG8=;", b"A:name;", b"X:extra;",
                  b"T:WEP;S:other;P:87654321;", b"ADMIN:secret;", b"R:\x00;"):
        check(good[:-1] + extra + b";")
        check(good[:-1] + extra)
    # Some router labels add an admin password without a key.
    for tail in (b"Admin123", b"Admin123;", b"Admin123;;", b";Admin123;", b"a;b:c", b"x", b"\\", b"a\\"):
        check(b"WIFI:S:test;T:WPA;P:12345678;" + tail)
        check(b"WIFI:S:test;P:12345678;" + tail)
    for mode in (b"", b"wpa", b"WPA2 ", b"WPA2", b"WPA-PSK", b"WPA2-PSK", b"WPA3", b"SAE", b"WPA/WPA2",
                 b"WPA2/WPA3", b"WPA2-PSK/WPA3-SAE", b"WPA2WPA3"):
        check(good.replace(b"WPA", mode))
    check(b"WIFI:S:Test Network;H:false;P:1234#abc;T:WPA2;;", b"Test Network", b"1234#abc")
    check(b"WIFI:T:WPA;S:a:b,c;P:12:34,56;;", b"a:b,c", b"12:34,56")
    check(rb'WIFI:P:ab\"cd\"#ef;T:WPA2-PSK;S:a\;b\\c\,d\:e;;', b"a;b\\c,d:e", b'ab"cd"#ef')
    check(rb'WIFI:T:WPA;S:a"b\q;P:1234\x56;;', b'a"b\\q', rb"1234\x56")
    check(rb'WIFI:T:WPA;S:"a";P:"123456\";;', b"a", rb'"123456"')
    check(rb"WIFI:T:WPA;S:test;P:1234567\;;", phrase=b"1234567;")
    check(rb"WIFI:T:WPA;S:test;P:1234567\\;;", phrase=b"1234567\\")
    check(rb"WIFI:T:WPA;S:test;P:12345678\;", phrase=b"12345678;")
    check(b"WIFI:T:WPA;S:" + b"a" * 32 + b";P:" + b"x" * 63 + b";;", b"a" * 32, b"x" * 63)
    check(b"WIFI:T:WPA;S:" + b"\\;" * 32 + b";P:" + b"\\:" * 63 + b";;", b";" * 32, b":" * 63)

    for i in range(len(good) - 2):
        refuse(good[:i], OTHER if i < 5 else NAME if i < 14 else PASSWORD)
    for payload in (b"x" + good, b"https://example.invalid/", b"WIFI", b"WIFI;S:test;", good + b"x" * 1024):
        refuse(payload, OTHER)
    for mode in (b"WEP", b"wep", b"WPA2-EAP", b"WPA2-Enterprise", b"nopass", b"None", b"open"):
        refuse(good.replace(b"WPA", mode), TYPE)
    for extra in (b"E:TTLS;", b"PH2:MSCHAPV2;", b"E:TTLS;admin"):
        refuse(good[:-1] + extra + b";", TYPE)
    for extra in (b"H:true;", b"H:TRUE;", b"H:1;", b"H:false;H:true;", b"H:true;admin"):
        refuse(good[:-1] + extra + b";", HIDDEN)
    for value in (b"", b"   ", b"a" * 33, b"x\x00x", b"x\ny", b"\x1b", b"\x7f", b"\x80"):
        refuse(good.replace(b"test", value), NAME)
    refuse(good.replace(b"S:test;", b""), NAME)
    for value in (b"", b"1234567", b'"1234567"', b"p" * 64, b"bad\x00pass", b"bad\rpass", b"bad\xffpass",
                  rb'a\"#unsafe', rb'12345678\"#', b"1234;5678"):
        refuse(good.replace(b"12345678", value), PASSWORD)
    refuse(good.replace(b"P:12345678;", b""), PASSWORD)
    # The phone's Wi-Fi service also joins open and hidden networks.
    for payload, name, phrase in (
            (good, b"test", b"12345678"), (good.replace(b"WPA", b"SAE"), b"test", b"12345678"),
            (b"WIFI:T:nopass;S:test;;", b"test", b""), (b"WIFI:T:nopass;S:test;P:;;", b"test", b""),
            (b"WIFI:S:test;P:left over;T:nopass;;", b"test", b""), (good[:-1] + b"H:true;;", b"test", b"12345678"),
            (rb'WIFI:T:WPA;S:test;P:12345678\"#;;', b"test", b'12345678"#'),
            ("WIFI:T:WPA;S:Caf\u00e9 \u65e5\u672c;P:12345678;;".encode(), "Caf\u00e9 \u65e5\u672c".encode(), b"12345678")):
        run(payload, name, phrase, OK, "any")
    for payload, reason in (
            (b"https://example.invalid/", OTHER), (good.replace(b"WPA", b"WEP"), TYPE), (good.replace(b"WPA", b"WPA2-EAP"), TYPE),
            (b"WIFI:S:test;;", PASSWORD), (b"WIFI:T:WPA;S:test;P:;;", PASSWORD), (b"WIFI:T:nopass;;", NAME),
            # Cut off, overlong, half of a pair, and past the last character
            (good.replace(b"test", b"\xc3"), NAME), (good.replace(b"test", b"\xc0\xaf"), NAME),
            (good.replace(b"test", b"\xed\xa0\x80"), NAME), (good.replace(b"test", b"\xf4\x90\x80\x80"), NAME),
            (good.replace(b"12345678", "p\u00e4ssword".encode()), PASSWORD)):
        run(payload, b"", b"", reason, "any")
print("OPENFLIP_QR_WIFI_OK")
