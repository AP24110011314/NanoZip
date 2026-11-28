export function subscribeJobEvents(eventsUrl, { onProgress, onDone, onError }) {
  const es = new EventSource(eventsUrl);
  let settled = false;

  es.addEventListener("progress", (ev) => {
    try {
      const data = JSON.parse(ev.data);
      if (onProgress) onProgress(data);
    } catch {
      // ignore malformed keepalive
    }
  });

  es.addEventListener("done", (ev) => {
    settled = true;
    es.close();
    try {
      const data = JSON.parse(ev.data);
      if (onDone) onDone(data);
    } catch {
      if (onDone) onDone({ state: "done" });
    }
  });

  es.onerror = () => {
    if (settled) return;
    es.close();
    if (onError) onError();
  };

  return () => {
    settled = true;
    es.close();
  };
}
