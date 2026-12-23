"""Small helper for tests: api.py METHOD path [json]. Reads the token from the private secrets file and never prints it."""
import configparser, json, os, ssl, sys, urllib.request as u
h = os.path.expanduser("~/bca182-secrets/")
c = configparser.ConfigParser(interpolation=None); c.read(h + "secrets.ini", encoding="utf-8-sig")
ctx = ssl.create_default_context(cafile=h + "tls/ca.crt")
def call(method, path, body=None):
    r = u.Request(f"https://{c['server']['lan_ip'].strip()}:8443/api/v1/{path}", method=method,
                  data=None if body is None else json.dumps(body).encode(),
                  headers={"Authorization": "Bearer " + c["p1"]["api_token"].strip(), "Content-Type": "application/json"})
    try: return json.load(u.urlopen(r, context=ctx, timeout=20))
    except u.HTTPError as e: return {"http": e.code, "body": e.read().decode()[:300]}
if __name__ == "__main__":
    print(json.dumps(call(sys.argv[1], sys.argv[2], json.loads(sys.argv[3]) if len(sys.argv) > 3 else None), indent=1))
