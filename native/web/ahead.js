// The body of a function with two arguments. Goes to another page of the site that is open, as if the owner had
// pressed Back or Forward to that address. A site that changes its page by itself then takes most of the old one
// away, and this says true. Otherwise the host loads the page.
const old = [...document.querySelectorAll("main *")];
history[how](null, "", to);
dispatchEvent(new PopStateEvent("popstate"));
return new Promise(done => {
  const look = () => {
    if (old.filter(part => part.isConnected).length * 2 > old.length) return;
    watch.disconnect();
    done(true);
  };
  const watch = new MutationObserver(look);
  watch.observe(document.documentElement, { childList: true, subtree: true });
  look();
  setTimeout(() => { watch.disconnect(); done(false); }, 1000);
});
