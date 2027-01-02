// Runs on web.whatsapp.com before its own scripts. While this phone isn't linked,
// the page with the code is enough. It needs far less memory and time than the
// whole program, which shows the same code. WhatsApp keeps the linked number
// under this name. Each visit tries only once, so the two can't send each other
// round in circles.
(() => {
  try {
    if (location.pathname !== '/' || localStorage.getItem('last-wid-md') || sessionStorage.getItem('openflip')) return;
    sessionStorage.setItem('openflip', '1');
    location.replace('/login/');
  } catch { /* No storage: stay. */ }
})();
