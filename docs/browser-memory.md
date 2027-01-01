# Browser memory on the 512 MB Nokia 2720 Flip

[OpenFlip](../README.md) · Proposed starting policy for WPE WebKit 2.54.6. See [TA-1168 engine metrics](handset-tests.md). Total WPE memory remains unmeasured.

Reuse **one on-demand host** with one WebKit context and at most one live top-level WebView. A launcher entry owns a URL and an icon. It allocates no WebKit resources until opened. Keep the LVGL shell, input handling, telephony and audio outside the browser service.

## What happens when you switch

| Action | Proposed behaviour |
| --- | --- |
| Boot or use the native phone | Leave WPE stopped. |
| Open a shortcut | Start the host if needed. Create a view and navigate to the saved URL. |
| Press Home, then quickly return to the same shortcut | Resume the same page, including its scroll position and unsent text, if still resident. Compare immediate exit with a 15-second grace period. |
| Open a different shortcut | Honour any page prompt about leaving. If accepted, destroy the old view, then create a fresh one in the same host. Back stays within the new visit. |
| Receive a call | Give the native UI the display and keys immediately. Never wait on JavaScript or a browser close prompt to ring or answer. |
| Close the browser, reach the idle timeout or run short of memory | Exit the browser service. Return to native UI and reopen from the shortcut on demand. A forced exit can lose unsaved work. |

## Isolation and saved logins

A fresh view separates navigation history. Use one ordinary [persistent network session](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/UIProcess/API/glib/WebKitNetworkSession.cpp#L250-L275) by default so the browser and a shortcut to the same site share sign-in state. Explicitly configure [persistent cookie storage](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/UIProcess/API/glib/WebKitCookieManager.cpp#L178-L208) on the writable data partition. Respect session-only cookies and site expiry. Test logout as well as login.

If separate accounts become useful, give each profile its own data, cache and cookie paths. Load only the chosen profile. Storage separation alone provides no process isolation. Keep WebKit sandboxing and cross-site process changes enabled. Do not promise web notifications with WPE stopped.

## Memory control

[WebKit can change processes during navigation](https://github.com/WebKit/WebKit/blob/wpewebkit-2.54.6/Source/WebKit/UIProcess/API/glib/WebKitWebContext.cpp#L439-L450). Even a single view can involve a host, networking and multiple web processes. Verify that all browser helpers belong to the same systemd service cgroup. Measure their total charge with [memory.current and memory.peak](https://docs.kernel.org/admin-guide/cgroup-v2.html), alongside system-wide available memory, swap and pressure.

Use [MemoryHigh and MemoryMax](https://www.freedesktop.org/software/systemd/man/latest/systemd.resource-control.html) for the whole service. Size them after measuring usable RAM with the modem online and peak native use during a call. Leave headroom for the kernel and graphics. Under pressure, discard a hidden page first. After a browser out-of-memory failure, return to Home without automatically reopening the failing URL.

## Handset tests

1. Measure native Home, the first page, a repeat visit and a browser exit. Confirm no browser processes remain after exit.
2. Alternate between a light page and a heavy site 20 times. Record peak memory during switches, settled memory after each switch and time to usable input. Check for retained views, growing memory, leaked history and lost sign-ins.
3. Compare immediate exit with a 15-second grace period. Check wakeups and battery drain with the lid shut. Keep the grace period only if faster returns justify its cost.
4. Ring the phone at peak page load, during a switch and with a hung browser. Verify answer, two-way audio, end and return to Home. Repeat with a forced browser exit. Reject any policy that loses a call or restarts the shell.
5. Repeat with any ARMv7 JIT or WebAssembly patches before carrying memory limits over to a custom engine.
