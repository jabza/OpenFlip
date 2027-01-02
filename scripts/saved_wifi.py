"""Keep one Wi-Fi network for RAM tests, so that nobody has to type it for each run.

Run this yourself. It asks for the name and the password, and Windows encrypts
both for your account (DPAPI). The file stays in private/, which Git ignores.
send-web-runtime.py --saved-wifi sends them over USB into the phone's memory.
Nothing prints or logs them. --forget deletes the file.
"""
import argparse
import ctypes
from getpass import getpass
from pathlib import Path
import sys

FILE = Path(__file__).resolve().parents[1] / 'private/test-wifi.dpapi'


class Blob(ctypes.Structure):
    _fields_ = [('size', ctypes.c_uint32), ('data', ctypes.c_void_p)]


def dpapi(name, data):
    """Encrypt or decrypt for this Windows user, without any dialog."""
    if sys.platform != 'win32':
        raise OSError('The saved network needs Windows')
    source = ctypes.create_string_buffer(data, len(data))
    given = Blob(len(data), ctypes.cast(source, ctypes.c_void_p))
    made = Blob()
    call = getattr(ctypes.WinDLL('crypt32', use_last_error=True), name)
    if not call(ctypes.byref(given), None, None, None, None, 1, ctypes.byref(made)):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        return ctypes.string_at(made.data, made.size)
    finally:
        free = ctypes.WinDLL('kernel32').LocalFree
        free.argtypes = [ctypes.c_void_p]
        free(made.data)


def record(name, password):
    """The line that openflip-wifi-connect reads."""
    name = name.encode('utf-8')
    if not 1 <= len(name) <= 32:
        raise ValueError('The name must have 1 to 32 bytes')
    if not 8 <= len(password) <= 63 or not all(' ' <= c <= '~' for c in password):
        raise ValueError('The password must have 8 to 63 ordinary characters')
    if any('#' in part for part in password.split('"')[1::2]):
        raise ValueError('The phone cannot take this # after a quotation mark yet')
    return f'OPENFLIP_JOIN {name.hex()} {password.encode("ascii").hex()}\n'.encode('ascii')


def load():
    if not FILE.is_file():
        raise ValueError('No saved network. The owner runs: py -B scripts/saved_wifi.py')
    return dpapi('CryptUnprotectData', FILE.read_bytes())


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--forget', action='store_true', help='delete the saved network')
    if parser.parse_args(argv).forget:
        FILE.unlink(missing_ok=True)
        print('Forgotten.')
        return
    name = input('Wi-Fi name (2.4 GHz, WPA2): ')
    line = record(name, getpass('Wi-Fi password (hidden while you type): '))
    FILE.parent.mkdir(exist_ok=True)
    FILE.write_bytes(dpapi('CryptProtectData', line))
    print('Saved for your Windows account only.')


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError) as error:
        sys.exit(str(error))
