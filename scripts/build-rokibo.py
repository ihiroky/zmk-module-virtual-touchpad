"""Build the Rokibo trial firmware from sibling checkouts (see docs/gesture-plan.md)."""
import os, shutil, subprocess, sys
import yaml
P = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
W = P + "/zmk-config-rokibo_rev2/.zmk/dya-studio"
R = P + "/zmk-config-rokibo_rev2"
O = P + "/zmk-module-virtual-touchpad/build/rokibo"
os.makedirs(O+"/firmware",exist_ok=True)
only=sys.argv[1:]
failed = False
for t in yaml.safe_load(open(R+"/build.yaml"))["include"]:
    n=t["artifact-name"]
    if only and n not in only: continue
    a=["west","build","-p","always","-s","zmk/app","-d",f"{O}/{n}","-b",t["board"]]
    if t.get("snippet"): a+=["-S",t["snippet"]]
    a+=["--",f"-DZephyr_DIR={W}/zephyr/share/zephyr-package/cmake",f"-DZMK_CONFIG={R}/config",f"-DZMK_EXTRA_MODULES={R};{P}/zmk-module-virtual-touchpad",f"-DSHIELD={t['shield']}"]
    with open(f"{O}/{n}.log","w") as l: r=subprocess.run(a,cwd=W,stdout=l,stderr=subprocess.STDOUT).returncode
    print(n,"ok" if r==0 else "FAILED",flush=True)
    failed = failed or r != 0
    if r==0: shutil.copy(f"{O}/{n}/zephyr/zmk.uf2",f"{O}/firmware/{n}.uf2")
sys.exit(failed)
