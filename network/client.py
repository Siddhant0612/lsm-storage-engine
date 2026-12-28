"""Python 3 SDK for the v3 UTF-8 endpoint. Mutations are never retried."""
import json
import os
import ssl
from urllib.parse import urlsplit
from urllib.request import Request, build_opener, HTTPSHandler, HTTPRedirectHandler, ProxyHandler


class NoRedirect(HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


class Client:
    def __init__(self, url="http://127.0.0.1:8787", token=None, cafile=None):
        parsed = urlsplit(url)
        if parsed.scheme != "https" and (parsed.scheme != "http" or parsed.hostname != "127.0.0.1"):
            raise ValueError("remote endpoints require HTTPS")
        self.url = url.rstrip("/")
        self.token = token or os.environ["LSM_TOKEN"]
        self.http = build_opener(ProxyHandler({}), NoRedirect(),
                                 HTTPSHandler(context=ssl.create_default_context(cafile=cafile)))

    def call(self, path, payload=None):
        data = json.dumps(payload).encode() if payload is not None else None
        req = Request(self.url + path, data, {"Authorization": "Bearer " + self.token,
                                              "Content-Type": "application/json"})
        with self.http.open(req, timeout=15) as response:
            return response.read().decode()

    def request(self, **payload):
        return json.loads(self.call("/v1/kv", payload))

    def get(self, key):
        return self.request(op="get", key=key)["value"]

    def put(self, key, value):
        return self.request(op="put", key=key, value=value)

    def delete(self, key):
        return self.request(op="delete", key=key)

    def batch(self, items):
        return self.request(op="batch", items=items)

    def scan(self, start, end, limit=100):
        return self.request(op="scan", start=start, end=end, limit=limit)["rows"]


if __name__ == "__main__":
    client = Client(os.getenv("LSM_URL", "http://127.0.0.1:8787"), cafile=os.getenv("LSM_CA"))
    client.put("demo:name", "Siddhant")
    print(client.get("demo:name"))
    print(client.scan("demo:", "demo;"))
