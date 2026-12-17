#!/usr/bin/env python3
"""Create GitHub repo (if missing) and push work/cbx2_414_ci to it."""
import json
import os
import subprocess
import sys

OWNER = "tianzi5555"
NAME = "android_kernel_iflytek_cbx2_4.14"
REPO_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "")
PROXY = "http://127.0.0.1:7890"


def token():
    t = os.environ.get("GH_TOKEN", "").strip()
    if t:
        return t
    r = subprocess.run(["git", "credential", "fill"],
                       input="protocol=https\nhost=github.com\n\n",
                       capture_output=True, text=True, timeout=300)
    for line in (r.stdout or "").splitlines():
        if line.startswith("password="):
            return line[9:].strip()
    return ""


def api(tok, method, path, body=None):
    cmd = ["curl.exe", "-sS", "-x", PROXY, "--ssl-no-revoke", "--max-time", "30",
           "-X", method, "-H", "Authorization: token %s" % tok,
           "-H", "Accept: application/vnd.github+json"]
    if body is not None:
        cmd += ["-d", json.dumps(body)]
    cmd.append("https://api.github.com" + path)
    out = subprocess.run(cmd, capture_output=True, text=True).stdout
    try:
        return json.loads(out)
    except Exception:
        return {"raw": out}


def main():
    tok = token()
    if not tok:
        sys.exit("!! no token")

    chk = api(tok, "GET", "/repos/%s/%s" % (OWNER, NAME))
    if chk.get("full_name"):
        print("repo exists:", chk["full_name"])
    else:
        res = api(tok, "POST", "/user/repos", {
            "name": NAME,
            "description": "CB-X2 (UNISOC UD710) Linux 4.14.98 OC/UV/thermal/ZRAM-writeback kernel CI",
            "private": False,
            "has_issues": True,
        })
        if not res.get("full_name"):
            sys.exit("!! create failed: %s" % res)
        print("repo created:", res["full_name"])

    env = dict(os.environ)
    env["GIT_TERMINAL_PROMPT"] = "0"
    url = "https://%s:%s@github.com/%s/%s.git" % (OWNER, tok, OWNER, NAME)

    def git(*args, check=True):
        r = subprocess.run(["git"] + list(args), cwd=REPO_DIR,
                           capture_output=True, text=True, env=env)
        print("git %s -> rc=%d" % (" ".join(args), r.returncode))
        if r.stdout.strip():
            print("  " + r.stdout.strip().splitlines()[-1])
        if r.returncode != 0 and r.stderr.strip():
            print("  ! " + r.stderr.strip().splitlines()[-1])
        if check and r.returncode != 0:
            sys.exit("!! git failed")
        return r

    if not os.path.isdir(os.path.join(REPO_DIR, ".git")):
        git("init", "-b", "main")
    git("add", "-A", check=False)
    st = subprocess.run(["git", "status", "--porcelain"], cwd=REPO_DIR,
                        capture_output=True, text=True).stdout
    if st.strip():
        git("commit", "-m", "CB-X2 4.14.98 OC/UV/thermal/ZRAM-writeback CI + Root APK")
    git("remote", "remove", "origin", check=False)
    git("remote", "add", "origin", url)
    push = subprocess.run(
        ["git", "-c", "http.sslBackend=openssl", "-c", "http.version=HTTP/1.1",
         "push", "-u", "origin", "main", "--force"],
        cwd=REPO_DIR, capture_output=True, text=True, env=env)
    print("push rc=%d" % push.returncode)
    if push.returncode != 0:
        print("!", (push.stderr or push.stdout)[-600:])
        sys.exit("!! push failed")
    subprocess.run(["git", "remote", "set-url", "origin",
                    "https://github.com/%s/%s.git" % (OWNER, NAME)],
                   cwd=REPO_DIR, capture_output=True, text=True)
    print("PUSH OK")


if __name__ == "__main__":
    main()
