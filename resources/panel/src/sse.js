import { reportFrontend, reportFrontendError } from './logger.js';

function createSSE(url) {
  // Events are not state: mounting a page must not replay the last notification.
  const listeners = new Set();
  const emit = data => listeners.forEach(listener => listener({ data }));
  let eventSource;
  let retry;
  let interrupted = false;

  function connect() {
    eventSource = new EventSource(url);
    eventSource.onopen = () => {
      reportFrontend("info", "[SSE] connection opened", { url });
      // Each connection starts at the latest event, so fetch missed state.
      if (interrupted) emit("RESYNC");
      interrupted = false;
    };
    eventSource.onmessage = event => emit(event.data);
    eventSource.onerror = error => {
      const { readyState } = eventSource;
      if (!interrupted) reportFrontendError("[SSE] connection error", { url, readyState, error });
      interrupted = true;
      // CONNECTING retries automatically. CLOSED (e.g. HTTP 503) does not.
      if (readyState === EventSource.CLOSED && !document.hidden) retry = setTimeout(connect, 5000);
    };
  }

  function onVisibilityChange() {
    clearTimeout(retry);
    if (document.hidden) return;
    if (eventSource.readyState === EventSource.CLOSED) connect();
    emit("RESYNC");
  }
  connect();
  document.addEventListener("visibilitychange", onVisibilityChange);
  return {
    subscribe(listener) {
      listeners.add(listener);
      return () => listeners.delete(listener);
    },
    close: () => {
      clearTimeout(retry);
      document.removeEventListener("visibilitychange", onVisibilityChange);
      eventSource.close();
      listeners.clear();
    }
  };
}

export const sse = createSSE('/api/sse');
