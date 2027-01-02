// Runs on web.whatsapp.com in the page's own world, before its scripts. WhatsApp
// needs more memory there than this phone has, so it goes without what we can't use.
(() => {
  // Two of its workers each bring a second copy of the program: one looks through the
  // text of old messages, the other reports how quickly the page reacts. In their place
  // stands a worker that does nothing and finds nothing. Chats are still found by name.
  const idle = ['WAWebFtsWorkerBundle', 'RSTWebWorker'], Worker = window.Worker;
  const nobody = () => {
    const worker = new EventTarget();
    const reply = data => {
      const event = new MessageEvent('message', { data });
      worker.dispatchEvent(event);
      worker.onmessage?.(event);
    };
    worker.onmessage = worker.onerror = null;
    worker.terminate = () => {};
    worker.postMessage = data => {
      const { __port: port, reqId: request } = data?.message ?? {};
      // The page waits for these answers before it connects.
      if (port) port.onmessage = ({ data: ask }) => {
        if (ask?.__command === '@@invoke') port.postMessage({ __id: ask.__id, __command: '@@response', __result: undefined });
      };
      if (request !== undefined) queueMicrotask(() => reply({ message: { reqId: request, result: [] } }));
    };
    return worker;
  };
  if (Worker) window.Worker = new Proxy(Worker, {
    construct: (target, given, own) => idle.includes(given[1]?.name) ? nobody() : Reflect.construct(target, given, own)
  });
  // The other phone asks how much room there is, and sends that much of the old
  // messages when this one is linked. WebKit doesn't say. All of it wouldn't fit.
  const estimate = async () => ({ quota: 64 * 1048576, usage: 0 });
  if (!navigator.storage) Object.defineProperty(Navigator.prototype, 'storage', { configurable: true, get: () => ({ estimate }) });
})();
