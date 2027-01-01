"""Fetch a temporary English Wikipedia portal for isolated WPE layout tests."""
from hashlib import sha256
from pathlib import Path
import sys
from urllib.request import Request, urlopen

URL = 'https://www.wikipedia.org/'
LIMIT = 1024 * 1024


def snapshot(source):
    if (len(source) > LIMIT or b'<title>Wikipedia</title>' not in source
            or b'id="searchInput"' not in source or b'\0' in source):
        raise ValueError('Unexpected Wikipedia portal')
    # This page runs under about:blank. Keep styling, disable scripts, external
    # resources, redirects via form submission and all active content.
    notice = """<!doctype html><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'; img-src data:; form-action 'none'; base-uri 'none'">
<style>body{padding-bottom:24px!important}
#of-trial{position:fixed;bottom:0;left:0;right:0;z-index:2147483647;background:#004020;
color:white;text-align:center;font:13px/22px sans-serif}</style>
"""
    text = source.decode('utf-8')
    return (notice + text + '<div id="of-trial">Wikipedia · Offline copy</div>').encode()


if __name__ == '__main__':
    request = Request(URL, headers={'User-Agent': 'OpenFlip/0.1 (https://github.com/jabza/OpenFlip; ARM layout test)'})
    with urlopen(request, timeout=20) as response:
        if response.geturl() != URL or response.headers.get_content_type() != 'text/html':
            raise SystemExit('Expected the HTTPS portal')
        data = response.read(LIMIT + 1)
    output = snapshot(data)
    if len(output) > LIMIT:
        raise SystemExit('Snapshot too large')
    Path(sys.argv[1]).write_bytes(output)
    print('Wikipedia offline source SHA256', sha256(data).hexdigest())
