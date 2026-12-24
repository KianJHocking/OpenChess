# 0002 – Use `HTTPClient` for Lichess REST calls

## Context

`LichessAPI::makeHttpRequest` (and `pollForGameEvent`) wrote raw `HTTP/1.1` requests on a
`WiFiClientSecure` and built the body by concatenating lines after the blank header line.
Lichess answers HTTP/1.1 requests with `Transfer-Encoding: chunked`, so the hex chunk-size
lines ended up inside the "JSON" body. The reader also exited as soon as `available()`
momentarily returned 0, truncating responses that arrive in several TLS records.

Symptom: `Lichess API: JSON parse error in verifyToken` followed by
`Invalid Lichess API token!` even with a valid token; Lichess mode never started.

## Options

1. **Arduino-ESP32 `HTTPClient` over `WiFiClientSecure`** – already used by `OtaUpdater`;
   handles status line, `Content-Length`, chunked decoding, timeouts; exposes the HTTP
   status code for diagnostics. Con: slightly more RAM per request than a raw socket.
2. Hand-roll a chunked / content-length / read-until-close parser – no new dependency,
   but more code and more edge cases to get wrong (this is how the bug happened).

## Decision

Option 1 for the one-shot REST endpoints (`/api/account`, `/api/account/playing`, move,
resign). The long-lived NDJSON game stream (`pollGameStream`) keeps its raw-socket reader
because `HTTPClient::getString()` would block on a never-ending body.

`makeHttpRequest` now returns the HTTP status code and the callers log
`HTTP <code>: <body>` on failure, so a genuinely bad token shows
`{"error":"No such token"}` instead of a generic message.

## Consequences

- Chunked and multi-record responses are decoded correctly.
- `getGameState()` (unused, and a stream endpoint) was removed rather than ported.
- Any future one-shot Lichess endpoint should go through `makeHttpRequest`.
