// Runs on web.whatsapp.com before its own scripts. While this phone isn't linked,
// the page with the code is enough. It needs far less memory and time than the
// whole program, which shows the same code. WhatsApp keeps the linked number
// under this name. Each visit tries only once, so the two can't send each other
// round in circles.
(() => {
  // Is anything over the list of chats that Escape would close? Without a list, as
  // on the page with the code, there is nothing. The host asks, so that Back leaves
  // at once when there is nothing to close.
  openflip.opened = () => {
    const list = document.getElementById('side');
    if (!list) return false;
    const typed = [...list.querySelectorAll('[contenteditable=true]')].some(e => e.textContent.trim());
    return typed || !!document.querySelector('#main,[role=dialog],[role=menu]') ||
      !list.contains(document.elementFromPoint(innerWidth / 2, innerHeight / 2));
  };
  try {
    if (location.pathname !== '/' || localStorage.getItem('last-wid-md') || sessionStorage.getItem('openflip')) return;
    sessionStorage.setItem('openflip', '1');
    location.replace('/login/');
  } catch { /* No storage: stay. */ }
})();
