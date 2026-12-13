declare global {
  interface Window {
    chrome?: {
      webview?: {
        postMessage(msg: unknown): void;
        addEventListener(type: 'message', listener: (ev: { data: unknown }) => void): void;
        removeEventListener(type: 'message', listener: (ev: { data: unknown }) => void): void;
      };
    };
  }
}

export function postHost(msg: Record<string, unknown>): void {
  window.chrome?.webview?.postMessage(msg);
}

export function onHostMessage(handler: (data: any) => void): () => void {
  const wv = window.chrome?.webview;
  if (!wv) return () => {};
  const listener = (ev: { data: unknown }) => {
    try {
      const payload = typeof ev.data === 'string' ? JSON.parse(ev.data) : ev.data;
      handler(payload);
    } catch {
      /* ignore malformed */
    }
  };
  wv.addEventListener('message', listener);
  return () => wv.removeEventListener('message', listener);
}
