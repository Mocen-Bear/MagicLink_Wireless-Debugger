export function requestOptions(
  method: string,
  body: unknown,
  raw: boolean,
  connection: string,
  id: () => string
): RequestInit {
  const headers: Record<string, string> = {};
  if (method === 'GET') return { method, headers };
  const requestId = id();
  headers['X-MagicLink-Connection'] = connection;
  headers['X-MagicLink-Request'] = requestId;
  if (body === undefined) return { method, headers };
  headers['Content-Type'] = raw
    ? 'application/octet-stream'
    : 'application/json';
  return {
    method,
    headers,
    body: raw
      ? (body as BodyInit)
      : JSON.stringify({ ...(body as object), request_id: requestId })
  };
}
