#!/usr/bin/env python3
"""Test runner for goose/build/test_nyaswarm with a local mock OpenAI HTTP/SSE server."""
import http.server
import json
import os
import subprocess
import sys
import threading
import time


class MockHandler(http.server.BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        body = self.rfile.read(length).decode("utf-8", "replace")
        req = json.loads(body) if body else {}

        if self.path == "/embeddings":
            resp = json.dumps({
                "data": [{"embedding": [0.1, 0.2, 0.3, 0.4]}],
                "usage": {"prompt_tokens": 5}
            }).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(resp)))
            self.end_headers()
            self.wfile.write(resp)
            return

        model = req.get("model", "")
        if model == "mock-nostream":
            assert req.get("stream") is False, f"expected stream=False, got {req}"
            assert "tools" not in req, f"expected no tools field, got {req}"
            resp = json.dumps({
                "choices": [{"message": {"content": "NOSTREAM_OK"}}],
                "usage": {"prompt_tokens": 3, "completion_tokens": 2}
            }).encode()
            self.send_response(200)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(resp)))
            self.end_headers()
            self.wfile.write(resp)
            return

        # Default: SSE streaming with reasoning_details, content chunks, tool_calls & usage
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()

        chunks = [
            {"choices": [{"delta": {"reasoning_details": [{"type": "reasoning.text", "text": "think!"}]}}]},
            {"choices": [{"delta": {"content": "Hello "}}]},
            {"choices": [{"delta": {"content": "from SSE!"}}]},
            {"choices": [{"delta": {"tool_calls": [{"index": 0, "id": "call_sse_1", "function": {"name": "list_dir", "arguments": "{\"path\":\".\"}"}}]}}]},
            {"choices": [], "usage": {"prompt_tokens": 11, "completion_tokens": 22}},
        ]
        for idx, ch in enumerate(chunks):
            line = f"data: {json.dumps(ch)}\n\n".encode()
            try:
                self.wfile.write(line)
                self.wfile.flush()
            except BrokenPipeError:
                return
            if idx == 1:
                time.sleep(0.08)
        try:
            self.wfile.write(b"data: [DONE]\n\n")
            self.wfile.flush()
        except BrokenPipeError:
            return


def main():
    bin_path = sys.argv[1] if len(sys.argv) > 1 else "./build/test_nyaswarm"
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), MockHandler)
    port = srv.server_address[1]
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    try:
        env = dict(os.environ, NYASWARM_TEST_MOCK_PORT=str(port))
        res = subprocess.run([bin_path], env=env)
        sys.exit(res.returncode)
    finally:
        srv.shutdown()
        srv.server_close()


if __name__ == "__main__":
    main()
