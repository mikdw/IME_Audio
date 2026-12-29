#!/usr/bin/env python3
"""提交 PR 前跑一遍的总验收（macOS）。

    python3 tools/check_before_pr.py              # 约几分钟：编译、单元测试、弄崩各部分、退出各 5 次
    python3 tools/check_before_pr.py --quits 50   # 退出各 50 次
    python3 tools/check_before_pr.py --soak-hours 8 --soak-speed 8   # 只跑长时间：8 小时录音，8 倍速
    python3 tools/check_before_pr.py --only quit  # 只跑名字里带 quit 的

全部在临时文件夹里跑，不碰正式安装的软件和它的数据，不录音，不联网。
系统会把故意弄崩的报告写进 ~/Library/Logs/DiagnosticReports，跑完只删自己产生的那几个。
识别模型从正式数据目录复制（APFS 复制不占空间），需要先在软件里装好 SenseVoice。
"""
import argparse, glob, http.server, json, os, random, re, shutil, signal, statistics, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOME = os.path.expanduser("~")
REPORTS = os.path.join(HOME, "Library/Logs/DiagnosticReports")
SENSE = "sherpa-onnx-sense-voice-zh-en-ja-ko-yue-2024-07-17"
APP = "imeaudio_acceptance"
PROGRAM = f"imeaudio_check_{os.getpid()}"   # 每次不同，才分得清崩溃报告是谁的
SPEECH = ("Good morning everyone. We should compare the memory usage before and after the change. [[slnc 1200]] "
          "The deployment failed twice last night because the database connection pool was exhausted. [[slnc 1200]] "
          "I moved to Chicago in nineteen ninety eight and worked at the hospital for eleven years. [[slnc 1200]] "
          "Please send me the report before Friday, and then we can decide what to do next. [[slnc 1500]]")


SENTENCES = SPEECH.count("[[slnc")


class Failed(Exception):
    pass


def check(ok, message):
    if not ok:
        raise Failed(message)


def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)


class Box:
    """一份隔离的软件和数据目录。"""

    def __init__(self, folder, build, models):
        self.home = os.path.join(folder, "home")
        self.data = os.path.join(self.home, "Library/Application Support")
        self.app = os.path.join(folder, "Acceptance.app")
        self.exe = os.path.join(self.app, "Contents/MacOS", PROGRAM)
        self.log = os.path.join(self.data, "acceptance.txt")
        os.makedirs(os.path.join(self.data, "sherpa/models"))
        os.makedirs(os.path.join(self.home, "Library/Logs"))
        # 系统总把崩溃报告写在真实的用户目录；链接过来，重开程序才找得到
        os.makedirs(REPORTS, exist_ok=True)
        os.symlink(REPORTS, os.path.join(self.home, "Library/Logs/DiagnosticReports"))
        os.makedirs(os.path.dirname(self.exe))
        for name in os.listdir(models):
            if name == SENSE or "streaming-zipformer-en" in name:
                subprocess.run(["cp", "-cR", os.path.join(models, name), os.path.join(self.data, "sherpa/models/")], check=True)
        built = os.path.join(ROOT, "app/ImeAudio.app/Contents")
        # 「这句说完没有」的模型：有就带上，验收不联网，不会自己下载
        eou = os.path.join(models, "../../eou")
        if os.path.isdir(eou):
            subprocess.run(["cp", "-cR", os.path.realpath(eou), self.data + "/"], check=True)
        shutil.copy(os.path.join(build, "tests/acceptance", APP), self.exe)
        for helper in ("ime_engine", "translate_worker"):
            source = os.path.join(built, "MacOS", helper)
            if os.path.exists(source):
                shutil.copy(source, os.path.dirname(self.exe))
        os.symlink(os.path.join(built, "Resources"), os.path.join(self.app, "Contents/Resources"))
        self.env = {"HOME": self.home, "CFFIXED_USER_HOME": self.home, "ACCEPT_BOX": self.home,
                    "QT_QPA_PLATFORM": "offscreen", "PATH": "/usr/bin:/bin", "TMPDIR": folder}
        plist = os.path.join(self.app, "Contents/Info.plist")
        with open(plist, "w") as f:
            json.dump({"CFBundleExecutable": PROGRAM, "CFBundleIdentifier": "com.imeaudio.acceptance",
                           "CFBundlePackageType": "APPL", "LSBackgroundOnly": True,
                           "LSEnvironment": {k: v for k, v in self.env.items() if k != "PATH"}}, f)
        subprocess.run(["plutil", "-convert", "xml1", plist], check=True)   # 有的 Python 装坏了 plistlib
        for name in os.listdir(os.path.dirname(self.exe)):
            run(["codesign", "-f", "-s", "-", os.path.join(os.path.dirname(self.exe), name)])

    def prepare(self, captions=False):
        self.reset()
        settings = os.path.join(self.data, "voice_ime.ini")   # 有旧设置而没先读过，软件会拒绝保存
        if os.path.exists(settings):
            os.remove(settings)
        done = run([self.exe], env={**self.env, "ACCEPT": "prepare", "CAPTIONS": "1" if captions else "0"})
        check(done.returncode == 0, f"cannot prepare the box: exit code {done.returncode} {done.stderr[-300:]}")

    def reset(self):
        for path in [self.log] + glob.glob(glob.escape(self.data) + "/transcripts/*"):
            if os.path.isfile(path):
                os.remove(path)
        for path in [os.path.join(self.data, "crashes")] + glob.glob(glob.escape(self.data) + "/*/quit_test*"):
            shutil.rmtree(path, ignore_errors=True) if os.path.isdir(path) else os.path.exists(path) and os.remove(path)

    def start(self, what, **env):
        return subprocess.Popen([self.exe], env={**self.env, "ACCEPT": what, **{k: str(v) for k, v in env.items()}},
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def finish(self, process, seconds):
        try:
            return process.wait(seconds)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            self.kill_all()
            raise Failed(f"did not end within {seconds} s; log: {self.lines()[-3:]}")

    def lines(self):
        if not os.path.exists(self.log):
            return []
        with open(self.log, encoding="utf8") as f:
            return [line.rstrip("\n").split(" ", 1) for line in f]

    def texts(self):
        return [text for _, text in self.lines()]

    def running(self):
        found = []
        for line in run(["ps", "axo", "pid=,command="]).stdout.splitlines():
            pid, _, command = line.strip().partition(" ")
            if command.startswith(self.app):
                found.append((int(pid), command[len(self.app):]))
        return found

    def kill_all(self):
        for _ in range(20):   # 重开程序可能正要再起一个
            left = self.running()
            for pid, _ in left:
                try:
                    os.kill(pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
            if not left:
                return
            time.sleep(0.1)

    def check_quit_time(self, ended):
        """软件自己有 8 秒的退出上限，到点也算正常退出码，所以要看用时。"""
        asked = [int(t.split()[1]) / 1000 for t in self.texts() if t.startswith("quit-at ")]
        check(asked, f"never asked to quit: {self.texts()}")
        check(ended - asked[-1] < 5, f"quitting took {ended - asked[-1]:.1f} s")

    def nothing_left(self, seconds=5):
        end = time.time() + seconds
        while self.running() and time.time() < end:
            time.sleep(0.1)
        left = self.running()
        self.kill_all()
        check(not left, f"still running after quitting: {left}")

    def transcript(self):
        return "\n".join(open(p, encoding="utf8").read() for p in glob.glob(glob.escape(self.data) + "/transcripts/*"))


def crash_reports():
    """这一次的软件和它的引擎留下的崩溃报告。"""
    found = set()
    for name in os.listdir(REPORTS) if os.path.isdir(REPORTS) else []:
        if name.startswith(PROGRAM):
            found.add(name)
        elif name.startswith(("ime_engine", "translate_worker")):
            with open(os.path.join(REPORTS, name), encoding="utf8", errors="replace") as f:
                if PROGRAM in f.read():
                    found.add(name)
    return found


def wait_for(condition, seconds, message):
    end = time.time() + seconds
    while time.time() < end:
        if condition():
            return
        time.sleep(0.1)
    raise Failed(message)


# ---- 各项检查 ----

def crash_and_reopen(box, how):
    box.reset()
    box.finish(box.start("crash-" + how, COUNT=100, ONCE=1), 60)
    wait_for(lambda: any("still open" in t for t in box.texts()), 60, f"was not reopened: {box.texts()}")
    texts = box.texts()
    check(texts[1] in ("started rows=100", "started rows=99"), f"sentences lost: {texts}")
    check("notice buttons=2" in texts, f"no Resume button: {texts}")
    box.nothing_left(30)
    check("QUIT IGNORED" not in box.texts(), "quitting was ignored")
    for saved in ("voice_ime.log", "*.ips"):
        records = glob.glob(glob.escape(box.data) + "/crashes/2*/" + saved)
        check(len(records) == 1, f"crash records {saved}: {records}")


def crash_loop(box):
    box.reset()
    box.finish(box.start("crash-segv", COUNT=5), 60)
    wait_for(lambda: box.texts().count("now segv") >= 4, 60, f"reopened too few times: {box.texts()}")
    time.sleep(6)
    check(box.texts().count("now segv") == 4, f"reopened more than 3 times: {box.texts()}")


def force_kill(box):
    box.reset()
    box.finish(box.start("crash-kill", COUNT=100), 60)
    time.sleep(3)
    check(len(box.lines()) == 1, "reopened after a forced quit")
    box.finish(box.start("report"), 60)
    check(box.texts()[1] in ("started rows=100", "started rows=99"), f"sentences lost: {box.texts()}")


def quits(box, what, times, **env):
    before = crash_reports()
    for i in range(times):
        box.reset()
        if "ARCHIVE" in env:
            subprocess.run(["cp", "-c", env["SOURCE"], env["ARCHIVE"]], check=True)
        code = box.finish(box.start("quit-" + what, DELAY=random.randrange(1000), **env), 90)
        ended = time.time()
        check(code == 0, f"exit code {code} at try {i + 1}")
        check("NOTHING TO INTERRUPT" not in box.texts(), f"the work was not running at try {i + 1}")
        box.check_quit_time(ended)
        check("last words" in box.transcript(), f"text lost at try {i + 1}")
        box.nothing_left()
    check(crash_reports() == before, f"crash reports: {crash_reports() - before}")


def quit_trouble(box):
    box.reset()
    check(box.finish(box.start("quit-crash", DELAY=0), 60) != 0, "did not crash")
    time.sleep(3)
    check(box.texts()[1:] == ["quitting"], f"reopened although the user quit: {box.texts()}")
    box.reset()
    start = time.time()
    box.finish(box.start("quit-hang", DELAY=0), 30)
    check(time.time() - start < 20, "the exit limit did not work")


def session_text(box):
    return " ".join(t[5:] for t in box.texts() if t.startswith("text "))


def words(text):
    return re.findall(r"[a-z0-9]+", text.lower())


def live(box, speech):
    box.prepare(captions=True)
    results = {}
    for fault in ("none", "kill-live", "hang-live", "kill-recognizer"):
        box.reset()
        box.finish(box.start("live-" + fault, AUDIO=speech), 180)
        box.nothing_left()
        texts = box.texts()
        check("NEVER FINISHED" not in texts and "NO ENGINE TO HIT" not in texts, f"{fault}: {texts}")
        check(fault == "none" or "hit engine" in texts, f"{fault}: engine was not hit: {texts}")
        if fault != "none":
            during = texts[texts.index("hit engine"):texts.index("stopping")]
            check(sum(t.startswith("text ") for t in during) >= 3, f"{fault}: no new sentences until the recording stopped: {texts}")
        results[fault] = words(session_text(box))
    check(len(results["none"]) > 30, f"nothing was recognized: {results['none']}")
    for fault, got in results.items():
        check(got == results["none"], f"{fault}: text changed\n  {' '.join(results['none'])}\n  {' '.join(got)}")
    box.prepare()


def files(box, speech, broken):
    results = {}
    second = speech.replace("speech", "second")   # 同一个文件只会加进列表一次
    shutil.copy(speech, second)
    for fault in ("none", "kill-decode", "kill-recognizer"):
        box.reset()
        box.finish(box.start("file-" + fault, FILES=f"{speech}:{broken}:{second}"), 180)
        box.nothing_left()
        texts = [t for t in box.texts() if t.startswith("file ")]
        check(len(texts) == 3, f"{fault}: {box.texts()}")
        check(fault == "none" or "hit engine" in box.texts(), f"{fault}: engine was not hit")
        check("cues=0 " in texts[1], f"{fault}: the broken file did not fail: {texts}")
        check(texts[0] == texts[2] and "cues=0 " not in texts[0], f"{fault}: {texts}")
        results[fault] = texts
    for fault, got in results.items():
        check(got == results["none"], f"{fault}: result changed: {got} / {results['none']}")


def long_transcript(box):
    box.reset()
    box.finish(box.start("lines", COUNT=5000), 120)
    line = next(t for t in box.texts() if t.startswith("line-ms"))
    median = float(re.search(r"median=([\d.]+)", line)[1])
    print(f"    {line}")
    check(median < 30, f"adding a line to a long transcript blocks the window: {line}")


def soak(box, speech, hours, speed):
    box.prepare(captions=True)
    before = crash_reports()
    process = box.start("soak", AUDIO=speech, HOURS=hours, SPEED=speed, KILL_EVERY_MIN=30)
    shown = 0
    end = time.time() + hours * 3600 / speed * 1.5 + 600
    while process.poll() is None and time.time() < end:
        time.sleep(2)
        texts = box.texts()
        for text in texts[shown:]:
            print("    " + text, flush=True)
        shown = len(texts)
    code = box.finish(process, 1)
    for text in box.texts()[shown:]:
        print("    " + text)
    box.nothing_left()
    samples = [dict(re.findall(r"([\w-]+)=([-\d.]+)", t)) for t in box.texts() if t.startswith("soak ")]
    check(code == 0 and any(t.startswith("soak-done") for t in box.texts()), f"ended early, exit code {code}")
    check(crash_reports() == before, f"crash reports: {crash_reports() - before}")
    for mark in ("NEVER FINISHED", "NO ENGINE TO HIT"):
        check(mark not in box.texts(), mark)
    # 引擎的内存在两三百到六百 MB 之间来回，单个样本说明不了什么，比两段的中位数。第一个小时算热身
    if len(samples) < 18:
        print("    too short to judge memory growth (needs 3 hours)")
    else:
        for key, allowed in (("main-mb", 60), ("engines-mb", 150)):
            early, late = (statistics.median(float(s[key]) for s in part) for part in (samples[6:12], samples[-6:]))
            print(f"    {key}: {early:.0f} -> {late:.0f}")
            check(late - early < allowed, f"{key} grew by {late - early:.0f} MB")
    # 机器忙时识别会排队，之后补上，所以看总数
    minutes, done = float(samples[-1]["minutes"]), next(t for t in box.texts() if t.startswith("soak-done"))
    texts, rows = (int(re.search(key + r"=(\d+)", done)[1]) for key in ("texts", "rows"))
    expected = minutes * 60 / seconds_of(speech) * SENTENCES
    check(texts == rows and texts > 0.95 * expected, f"sentences went missing: {texts} texts, {rows} rows, about {expected:.0f} expected")
    check(max(float(s["worst-gap-ms"]) for s in samples) < 3000, "the window was blocked for over 3 s")
    check(float(samples[-1]["behind-s"]) < 30, "the app cannot keep up")


def seconds_of(wav):
    return (os.path.getsize(wav) - 44) / 32000


def unit_tests(folder):
    exe = os.path.join(ROOT, "app/imeaudio_tests")
    shards = 4
    running = []
    for i in range(shards):
        home = os.path.join(folder, f"unit{i}")
        os.makedirs(os.path.join(home, "tmp"))
        env = {**os.environ, "HOME": home, "CFFIXED_USER_HOME": home, "TMPDIR": os.path.join(home, "tmp"),
               "QT_QPA_PLATFORM": "offscreen", "GTEST_TOTAL_SHARDS": str(shards), "GTEST_SHARD_INDEX": str(i)}
        out = open(os.path.join(folder, f"unit{i}.txt"), "w+")
        running.append((subprocess.Popen([exe], env=env, stdout=out, stderr=out), out))
    passed, bad = 0, []
    for process, out in running:
        try:
            code = process.wait()
        except BaseException:   # 被中断
            for other, _ in running:
                other.kill()
            raise
        out.seek(0)
        text = out.read()
        passed += sum(int(n) for n in re.findall(r"\[  PASSED  \] (\d+) test", text))
        bad += re.findall(r"^\[  FAILED  \] (\S+\.\S+)$", text, re.M)
        if code and not bad:
            bad.append(f"exit code {code}: {text[-300:]}")
    print(f"    {passed} passed")
    check(not bad, "failed: " + ", ".join(sorted(set(bad))))


def build(folder):
    version = os.path.join(ROOT, "src/app/version.h")   # 每次构建都会改写它，用完还原
    kept = open(version, "rb").read()
    try:
        for target in ([], ["--target", APP]):
            done = run(["cmake", "--build", folder, *target])
            check(done.returncode == 0, (done.stdout + done.stderr)[-3000:])
    finally:
        with open(version, "wb") as f:
            f.write(kept)


class SlowServer(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        self.send_response(200)
        self.send_header("Content-Length", "500000000")
        self.end_headers()
        try:
            while True:
                self.wfile.write(b"x" * 200000)
                time.sleep(0.01)
        except OSError:
            pass

    def log_message(self, *args):
        pass


def make_speech(folder):
    aiff, wav = os.path.join(folder, "speech.aiff"), os.path.join(folder, "speech.wav")
    subprocess.run(["say", "-v", "Samantha", "-o", aiff, SPEECH], check=True)
    subprocess.run(["afconvert", "-f", "WAVE", "-d", "LEI16@16000", "-c", "1", aiff, wav], check=True)
    # afconvert 会在头里垫一大段，去掉它，后面按 44 字节的头读
    raw = open(wav, "rb").read()
    pcm = raw[raw.index(b"data") + 8:]
    with open(wav, "wb") as f:
        size = len(pcm)
        f.write(b"RIFF" + (36 + size).to_bytes(4, "little") + b"WAVEfmt " + (16).to_bytes(4, "little")
                + (1).to_bytes(2, "little") * 2 + (16000).to_bytes(4, "little") + (32000).to_bytes(4, "little")
                + (2).to_bytes(2, "little") + (16).to_bytes(2, "little") + b"data" + size.to_bytes(4, "little") + pcm)
    return wav


def make_meeting(speech):
    """约 15 分钟的录音：一秒钟转录不完，退出时才真的在转。"""
    path = os.path.join(os.path.dirname(speech), "meeting.wav")
    with open(speech, "rb") as f:
        head, pcm = f.read(44), f.read()
    size = len(pcm) * 30
    with open(path, "wb") as f:
        f.write(head[:4] + (36 + size).to_bytes(4, "little") + head[8:40] + size.to_bytes(4, "little") + pcm * 30)
    return path


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", default=os.path.join(ROOT, "build"), help="构建目录")
    parser.add_argument("--no-build", action="store_true", help="不重新编译")
    parser.add_argument("--quits", type=int, default=5, help="每种情况退出几次")
    parser.add_argument("--only", default="", help="只跑名字里含这个词的")
    parser.add_argument("--models", default=os.path.join(HOME, "Library/Application Support/sherpa/models"))
    parser.add_argument("--soak-hours", type=float, default=0, help="只跑长时间：录音总时长（小时）")
    parser.add_argument("--soak-speed", type=float, default=8, help="几倍速")
    args = parser.parse_args()
    if sys.platform != "darwin":
        sys.exit("macOS only")

    if args.quits < 1:
        sys.exit("--quits must be at least 1")
    if args.soak_hours and args.only:
        sys.exit("--soak-hours runs alone, without --only")
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))   # 也走下面的清理
    folder = os.path.realpath(tempfile.mkdtemp(prefix="imeaudio-", dir="/tmp"))
    failed = []
    ran = []
    box = None

    def step(name, work):
        if args.only and args.only not in name and name != "build":
            return True
        if name != "build":
            ran.append(name)
        start = time.time()
        print(f"… {name}", flush=True)
        try:
            work()
            print(f"✓ {name} ({time.time() - start:.0f} s)", flush=True)
            return True
        except Exception as error:   # 一项出了意外也接着跑后面的
            kind = "" if isinstance(error, Failed) else type(error).__name__ + ": "
            print(f"✗ {name}: {kind}{error}", flush=True)
            if box:
                box.kill_all()
            failed.append(name)
            return False

    os.makedirs(REPORTS, exist_ok=True)
    before = set(os.listdir(REPORTS))
    try:
        if not args.no_build and not step("build", lambda: build(args.build)):
            sys.exit(1)
        # 平时编译不会更新验收程序；跑着旧的会得出错误结论
        ours, theirs = (os.path.join(*p) for p in ((args.build, "tests/acceptance", APP), (ROOT, "app/ImeAudio.app/Contents/MacOS/ImeAudio")))
        if not os.path.exists(ours) or os.path.getmtime(ours) < os.path.getmtime(theirs):
            sys.exit("the acceptance program is older than the app, run without --no-build")
        if not os.path.isdir(os.path.join(args.models, SENSE)):
            sys.exit(f"SenseVoice is not installed in {args.models}")
        box = Box(folder, args.build, args.models)
        box.prepare()
        speech = make_speech(folder)

        if args.soak_hours:
            step("soak", lambda: soak(box, speech, args.soak_hours, args.soak_speed))
        else:
            meeting = make_meeting(speech)
            broken = os.path.join(folder, "broken.mp4")
            with open(broken, "wb") as f:
                f.write(random.Random(1).randbytes(200000))
            archive = os.path.join(folder, "big.tar.bz2")
            server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), SlowServer)
            server.daemon_threads = True
            threading.Thread(target=server.serve_forever, daemon=True).start()

            def make_archive():
                os.makedirs(os.path.join(folder, "big"))
                for i in range(4):
                    with open(os.path.join(folder, "big", f"f{i}.bin"), "wb") as f:
                        f.write(os.urandom(40_000_000))
                subprocess.run(["tar", "-cjf", archive, "-C", folder, "big"], check=True)

            def quit_extract():
                make_archive()
                quits(box, "extract", args.quits, SOURCE=archive, ARCHIVE=os.path.join(box.data, "sherpa/quit.tar.bz2"))

            step("unit tests", lambda: unit_tests(folder))
            for how in ("segv", "throw", "trap"):
                step(f"crash: {how}", lambda how=how: crash_and_reopen(box, how))
            step("crash loop", lambda: crash_loop(box))
            step("forced quit", lambda: force_kill(box))
            step("live, engine faults", lambda: live(box, speech))
            step("files, engine faults", lambda: files(box, speech, broken))
            step("long transcript", lambda: long_transcript(box))
            step("quit while extracting", quit_extract)
            step("quit while downloading", lambda: quits(box, "download", args.quits, URL=f"http://127.0.0.1:{server.server_port}/x"))
            step("quit while transcribing", lambda: quits(box, "file", args.quits, FILES=meeting))
            step("quit while recording", lambda: quits(box, "record", args.quits, AUDIO=speech))
            step("trouble while quitting", lambda: quit_trouble(box))
    except BaseException:
        print(f"\nStopped. Files are kept in {folder}")
        raise
    finally:
        if box:
            box.kill_all()
        ours = crash_reports() | {n for n in os.listdir(REPORTS) if n.startswith("crash_probe-") and n not in before}
        for name in ours:
            os.remove(os.path.join(REPORTS, name))

    if failed:
        print(f"\nFAILED: {', '.join(failed)}\nLogs are kept in {folder}")
        sys.exit(1)
    shutil.rmtree(folder, ignore_errors=True)
    if not ran:
        sys.exit(f"nothing is named {args.only!r}")
    print("\nAll good")


if __name__ == "__main__":
    main()
