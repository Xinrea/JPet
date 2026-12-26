"""Exercise the real panel API with an isolated native macOS smoke-test profile."""

import argparse
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "build/macos-arm64/bin/JPet/JPet.app/Contents/MacOS/JPet"


def request(port, path, payload=None, content_type="application/json", headers=None, method=None, body=None):
    if body is None and payload is not None:
        body = json.dumps(payload).encode()
    req = urllib.request.Request(
        f"http://127.0.0.1:{port}" + path,
        data=body,
        headers={"Content-Type": content_type, **(headers or {})},
        method=method,
    )
    try:
        with urllib.request.urlopen(req, timeout=1) as response:
            return response.status, json.load(response)
    except urllib.error.HTTPError as error:
        return error.code, json.load(error)


def check_account_routes(port):
    # The isolated profile has no cookies. Never generate a QR code or poll with a key.
    assert request(port, "/api/account") == (200, {"login": False, "info": {}})
    assert request(port, "/api/account", method="DELETE") == (200, {"success": True})
    for suffix in ("", "?qrcode_key="):
        assert request(port, "/api/account/qr-status" + suffix) == (
            400, {"success": False, "error": "二维码尚未生成"}
        )

    # Avatar errors have an empty body rather than a JSON payload.
    for query, status in (("uid=1", 400), ("v=missing", 400), ("uid=invalid&v=missing", 404)):
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/api/account/avatar?{query}", timeout=1):
                raise AssertionError(f"unexpected avatar for {query}")
        except urllib.error.HTTPError as error:
            assert error.code == status and error.headers["Cache-Control"] == "no-store", query
            assert error.read() == b""
    print("PASS empty account, missing QR key and avatar validation")


def check_game_routes(port):
    code, profile = request(port, "/api/profile")
    assert code == 200 and profile["starcnt"] == 0 and "speed" in profile["attributes"]
    assert profile["clothes"] == {"current": 0, "unlock": [True, False, False]}
    code, parts = request(port, "/api/parts")
    assert code == 200 and parts["ParamCloth1"] is True and parts["ParamCloth2"] is False
    code, achievements = request(port, "/api/achievements")
    assert code == 200 and achievements["total"] == len(achievements["list"]) > 0
    assert achievements["unlocked"] == sum(item["unlocked"] for item in achievements["list"])

    assert request(port, "/api/clothes/0", method="POST") == (200, {"success": True})
    assert request(port, "/api/clothes/1", method="POST") == (409, {"error": "衣装尚未解锁"})
    assert request(port, "/api/attr/exp", method="POST") == (409, {"error": "无效属性"})
    assert request(port, "/api/attr/speed", method="DELETE") == (409, {"error": "没有可返还的属性点"})
    assert request(port, "/api/star", method="POST") == (409, {"error": "五项属性均需达到 53 才能升星"})
    print("PASS game profile, parts, achievements, clothes and action errors")


def check_task_routes(port):
    code, tasks = request(port, "/api/task")
    assert code == 200 and tasks["current"] is None and tasks["queue"] == []
    # Task IDs use stoi; the same value is a valid (but absent) 64-bit queue entry ID.
    bad_request = (400, {"error": "任务操作失败，请刷新后重试"})
    assert request(port, "/api/task/2147483648/start", method="POST") == bad_request
    assert request(port, "/api/task/queue/2147483648", method="DELETE") == (409, {"error": "该排队任务已开始或已被移除"})
    code, result = request(port, "/api/task/queue/upgrade", method="POST")
    assert code == 409 and "星星不足" in result["error"]

    code, tasks = request(port, "/api/task/1/start", method="POST")
    assert code == 200 and tasks["current"]["id"] == 1
    assert request(port, "/api/task/1/start", method="POST") == (409, {"error": "已有任务在运行或排队，请加入队列"})
    code, tasks = request(port, "/api/task/1/queue", method="POST")
    assert code == 200 and [item["id"] for item in tasks["queue"]] == [1]
    entry = f'/api/task/queue/{tasks["queue"][0]["entry_id"]}'
    assert request(port, entry + "/move", {}) == bad_request
    assert request(port, entry + "/move", {"direction": -1}) == (409, {"error": "已到达队列边界"})
    code, tasks = request(port, entry, method="DELETE")
    assert code == 200 and tasks["queue"] == []
    code, tasks = request(port, "/api/task/1/cancel", method="POST")
    assert code == 200 and tasks["current"] is None
    print("PASS task status, actions, queue and request errors")


def post_empty(port, path, settings):
    req = urllib.request.Request(f"http://127.0.0.1:{port}" + path, data=json.dumps(settings).encode(),
                                 headers={"Content-Type": "application/json"})
    with urllib.request.urlopen(req, timeout=1) as response:
        assert response.status == 200 and response.read() == b""


def check_config_routes(port):
    audio = {"volume": 20, "mute": False, "touch_volume": 100, "touch_audio": True,
             "idle_volume": 100, "idle_audio": True}
    assert request(port, "/api/config/audio") == (200, audio)
    audio.update(volume=37, mute=True, touch_volume=41, touch_audio=False, idle_volume=63)
    post_empty(port, "/api/config/audio", audio)
    assert request(port, "/api/config/audio") == (200, audio)

    shortcuts = [{"type": 3, "param": ""} for _ in range(4)]
    assert request(port, "/api/config/shortcut") == (200, shortcuts)
    shortcuts[2] = {"type": 4, "param": "smoke"}
    post_empty(port, "/api/config/shortcut/2", shortcuts[2])
    assert request(port, "/api/config/shortcut") == (200, shortcuts)
    assert request(port, "/api/dialog/browse/unknown") == (200, {"success": False})
    print("PASS audio and shortcut defaults, updates and unknown browse type")


def check_notification_routes(port, config_path):
    path = "/api/config/notify"
    watches = [{"uid": "789", "uname": ""}, {"uid": "123", "uname": ""}]
    settings = {"dynamic": True, "live": False, "update": True}
    expected = (200, {**settings, "watch_list": watches})
    assert request(port, path) == expected
    previous = config_path.read_bytes()
    for method, uid in (("PUT", "456"), ("DELETE", "789")):
        assert request(port, path, {"uid": uid}, method=method) == (503, {"error": "通知服务尚未就绪"})
        assert request(port, path) == expected
        assert config_path.read_bytes() == previous

    changed = {"dynamic": False, "live": True, "update": False}
    post_empty(port, path, changed)
    assert request(port, path) == (200, {**changed, "watch_list": watches})
    post_empty(port, path, settings)
    print("PASS notification settings, configured order and read-only follows without watchers")


def check_other_updates(port, config_path):
    path = "/api/config/other"
    for track in (False, True):
        settings = {"track": track, "dropfile": not track}
        post_empty(port, path, settings)
        assert request(port, path) == (200, settings)
        contents = config_path.read_text()
        for key, value in settings.items():
            assert re.search(rf"^\s*{key}\s*=\s*{json.dumps(value)}\s*$", contents, re.MULTILINE)
        assert re.search(r"^\s*extra\s*=\s*7\s*$", contents, re.MULTILINE)
    print("PASS interaction settings readback, persistence and unrelated fields")


def main(gui=False, app=APP, saved_endpoint=None):
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    with tempfile.TemporaryDirectory(prefix="jpet-voice-smoke-") as profile:
        env = dict(os.environ, JPET_DATA_DIR=profile, JPET_SMOKE_PORT=str(port))
        if gui:
            # The window smoke mode intentionally skips the panel server.
            # Verify its lifecycle separately, then exercise the panel API.
            window = subprocess.run([str(app), "--smoke-test"], env=env,
                                    capture_output=True, timeout=15)
            if window.returncode:
                raise RuntimeError(f"Native window startup failed ({window.returncode}): "
                                   + (window.stdout + window.stderr).decode(errors="replace")[-2000:])
            print("PASS native pet window startup/exit")
        elif saved_endpoint:
            # Only the presence flag is needed. Never put a test secret in the keychain.
            Path(profile, "jpet.toml").write_text(
                '[other]\ntrack = "invalid"\ndropfile = false\nextra = 7\n'
                f'[voice]\nchat_provider = "thirdparty"\nchat_key_thirdparty = true\nchat_base_url = "{saved_endpoint}"\n'
            )
        else:
            # Valid TOML with invalid section types must behave like missing
            # settings without discarding unrelated values or valid follows.
            Path(profile, "jpet.toml").write_text(
                'voice = false\nother = 1\n[notify]\nlive = false\nfollowList = ["789", 4, "123"]\n'
            )
        process = subprocess.Popen([str(app), "--panel-smoke-test"], env=env,
                                   stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 4
            while time.monotonic() < deadline:
                if process.poll() is not None:
                    output, errors = process.communicate()
                    raise RuntimeError(f"Native app startup failed ({process.returncode}): "
                                       + (output + errors).decode(errors="replace")[-2000:])
                try:
                    code, config = request(port, "/api/config/voice")
                    break
                except urllib.error.URLError:
                    time.sleep(0.05)
            else:
                raise RuntimeError("Panel server did not start")
            assert code == 200 and not {"api_key", "has_api_key", "workspace_id"} & config.keys()
            config_path = Path(profile, "jpet.toml")
            if saved_endpoint:
                assert request(port, "/api/config/notify") == (
                    200, {"dynamic": True, "live": True, "update": True, "watch_list": None}
                )
                assert request(port, "/api/config/other") == (200, {"track": True, "dropfile": False})
                assert config["chat_keys"]["thirdparty"] and config["chat_base_url"] == saved_endpoint
                changed = {"chat_provider": "thirdparty", "chat_base_url": "https://new.example.org/v1"}
                code, result = request(port, "/api/config/voice", changed)
                assert code == 400 and "API Key" in result["error"]
                assert request(port, "/api/config/voice")[1]["chat_base_url"] == saved_endpoint
                assert request(port, "/api/config/voice", {"input_mode": "hold"})[0] == 200
                assert request(port, "/api/config/voice", {"chat_provider": "deepseek"})[0] == 200
                assert request(port, "/api/config/voice", changed)[0] == 400
                print("PASS third-party key stays bound to its endpoint across provider changes")
                # Reading an invalid field falls back without overwriting it on save.
                assert re.search(r"""^\s*track\s*=\s*["']invalid["']""", config_path.read_text(), re.MULTILINE)
                check_other_updates(port, config_path)
                return
            if not gui:
                check_notification_routes(port, config_path)
            check_account_routes(port)
            check_game_routes(port)
            check_task_routes(port)
            check_config_routes(port)
            # Invalid scales must be rejected before touching the native window.
            for scale in [0, -1, 0.09, 3.1, None, True, "1"]:
                code, result = request(port, "/api/config/display", {"green": False, "limit": False, "scale": scale})
                assert code == 400 and "缩放" in result["error"], (scale, result)
            # No chat service is chosen until the user picks one; each service keeps its own key.
            assert config["input_mode"] == "toggle" and config["chat_provider"] == "" and config["chat_model"] == "" and config["chat_base_url"] == ""
            assert [provider["id"] for provider in config["chat_providers"]] == ["deepseek", "openrouter", "thirdparty"]
            assert config["chat_keys"] == {"deepseek": False, "openrouter": False, "thirdparty": False} and config["chat_vision"] is False
            assert config["chat_context_window"] == 32768
            for invalid in [None, False, "32768", 32768.0, 4095, -1, 10_000_001, 2**64 - 1]:
                assert request(port, "/api/config/voice", {"chat_context_window": invalid})[0] == 400, invalid
            # Speech is synthesised on this machine in Joi's voice: no synthesis model or voice to choose.
            assert not {"provider", "model", "voice", "engine", "cascade", "stt", "tts_model", "tts_voice"} & config.keys()
            assert "catalog" not in config and "has_chat_api_key" not in config
            # Mode can be saved before credentials are configured.
            # A save must replace the file, never truncate the last good copy.
            previous = config_path.read_bytes()
            with config_path.open("rb") as old:
                assert request(port, "/api/config/voice", {"input_mode": "hold"})[1]["input_mode"] == "hold"
                assert old.read() == previous
            assert config_path.read_bytes() != previous
            # The file is writable but creating a replacement is not. Report
            # the failed save without damaging the last successful one.
            if os.geteuid() != 0:
                previous = config_path.read_bytes()
                try:
                    os.chmod(profile, 0o500)
                    code, result = request(port, "/api/config/voice", {"input_mode": "toggle"})
                    assert code == 500 and result["error"]
                    assert result["applied"]["input_mode"] == "toggle"
                    assert request(port, "/api/config/voice")[1]["input_mode"] == "toggle"
                    assert "chat_api_key" not in result["applied"]
                    assert config_path.read_bytes() == previous
                finally:
                    os.chmod(profile, 0o700)
                assert request(port, "/api/config/voice", {"input_mode": "hold"})[0] == 200
            for invalid_mode in ["", "invalid", None, 123, False]:
                assert request(port, "/api/config/voice", {"input_mode": invalid_mode})[0] == 400
            assert request(port, "/api/config/voice")[1]["input_mode"] == "hold"
            # The shortcut is recorded as KeyboardEvent.code keys; the default is the platform's previous fixed key.
            assert config["shortcut"] in ("Alt", "Control") and config["shortcut_default"] is True and config["shortcut_name"] in ("Option", "Ctrl")
            code, saved = request(port, "/api/config/voice", {"shortcut": "Space+ControlRight"})
            assert code == 200 and saved["shortcut"] == "ControlRight+Space" and saved["shortcut_default"] is False, saved
            assert saved["shortcut_name"].endswith(" + 空格") and saved["input_mode"] == "hold"
            for invalid_key, error in [("KeyA", "打字"), ("ShiftLeft+KeyA", "打字"), ("Fn", "快捷键"), ("Control+", "快捷键"),
                                       ("ControlLeft+AltLeft+MetaLeft+ShiftLeft+KeyK", "4 个键"), (None, "快捷键"), (1, "快捷键")]:
                code, result = request(port, "/api/config/voice", {"shortcut": invalid_key})
                assert code == 400 and error in result["error"], (invalid_key, result)
            assert request(port, "/api/config/voice", {"input_mode": "hold"})[1]["shortcut"] == "ControlRight+Space"
            assert request(port, "/api/voice")[1]["shortcut"] == saved["shortcut_name"]
            # Recording a new shortcut pauses the saved one.
            assert request(port, "/api/voice/shortcut-recording", {"active": True})[0] == 200
            assert request(port, "/api/voice/shortcut-recording", {"active": False})[0] == 200
            for invalid in [{}, {"active": "yes"}, {"active": 1}]:
                assert request(port, "/api/voice/shortcut-recording", invalid)[0] == 400, invalid
            assert request(port, "/api/voice/shortcut-recording", {"active": True}, "text/plain")[0] == 403
            # Microphone and speaker default to the system devices; a saved id need not be connected.
            assert config["input_device"] == "" and config["output_device"] == ""
            assert all(isinstance(config["audio_devices"][kind], list) for kind in ("inputs", "outputs"))
            assert all(device["id"] for device in config["audio_devices"]["inputs"] + config["audio_devices"]["outputs"])
            code, saved = request(port, "/api/config/voice", {"input_device": "unplugged-mic", "output_device": "unplugged-speaker"})
            assert code == 200 and saved["input_device"] == "unplugged-mic" and saved["output_device"] == "unplugged-speaker"
            assert request(port, "/api/config/voice", {"input_mode": "toggle"})[1]["output_device"] == "unplugged-speaker"
            for invalid in [{"input_device": "mic\nother"}, {"output_device": 1}, {"output_device": "x" * 257}]:
                assert request(port, "/api/config/voice", invalid)[0] == 400, invalid
            assert request(port, "/api/config/voice", {"input_device": "", "output_device": "", "input_mode": "hold"})[1]["input_device"] == ""
            try:
                urllib.request.urlopen(f"http://127.0.0.1:{port}/api/powerlive")
                raise AssertionError("the PowerLive account API is gone")
            except urllib.error.HTTPError as missing:
                assert missing.code == 404
            voice = request(port, "/api/voice")[1]
            assert voice["microphone_on"] is False and voice["input_mode"] == "hold" and voice["model"] == ""
            if sys.platform == "darwin":
                # Reading status must not prompt, and untrusted requests must not reach AVFoundation.
                assert voice["microphone_permission"] in {"not_determined", "authorized", "denied", "restricted"}
                assert request(port, "/api/voice/microphone-permission", {}, "text/plain")[0] == 403
            else:
                assert "microphone_permission" not in voice
            assert set(voice["available_tools"]) == {"get_game_profile", "get_game_clothes", "get_task_catalog", "get_current_task", "get_task_queue", "get_task_history", "get_game_achievements", "get_game_statistics", "game_action", "jpet_settings", "web_search", "web_fetch", "bilibili", "open_url"}  # view_desktop needs a model that reads images
            # Recognition (SenseVoice) and synthesis (Qwen3-TTS) download as one model set.
            assert voice["speech_model"]["state"] == "missing" and voice["speech_model"]["total"] > 1_500_000_000
            code, history = request(port, "/api/voice/history")
            assert code == 200 and history == {"list": [], "limit": 200, "error": ""}
            # Typed chat needs a message and the AI service settings; nothing is queued without them.
            assert voice["replying"] is False
            for message, error in [({"text": "  "}, "消息不能为空"), ({"text": 1}, "消息格式不正确"), ({"text": "你好"}, "大模型服务")]:
                code, result = request(port, "/api/voice/chat", message)
                assert code == 400 and error in result["error"], result
            assert request(port, "/api/voice/chat/stop", {})[0] == 200
            # These requests never create a credential in the real keychain.
            for invalid in [{"chat_provider": "deepseek", "chat_api_key": "key with spaces"},
                            {"chat_provider": "deepseek", "chat_api_key": "sk-x\r\nInjected: yes"},
                            {"chat_provider": "deepseek", "chat_model": "m", "chat_vision": "yes"},
                            {"chat_api_key": "sk-no-service"}, {"chat_provider": "bailian"}, {"chat_provider": 1},
                            {"chat_provider": "thirdparty"}, {"chat_provider": "thirdparty", "chat_base_url": "http://example.com/v1"},
                            {"chat_provider": "thirdparty", "chat_base_url": "https://user:pw@example.com"},
                            {"chat_provider": "deepseek", "chat_model": "bad model"}]:
                assert request(port, "/api/config/voice", invalid)[0] == 400, invalid
            # Even for a built-in service, validate the URL before discarding it.
            invalid_chat = {"chat_provider": "deepseek", "chat_base_url": "invalid", "chat_vision": 1}
            for fields, error in [({"input_device": 1, "chat_model": 1}, "请重新选择麦克风和扬声器"),
                                  ({"chat_model": 1}, "请选择有效的模型"),
                                  ({}, "接口地址需以 https:// 开头（本机地址可用 http://），且不能包含账号信息")]:
                assert request(port, "/api/config/voice", {**invalid_chat, **fields}) == (400, {"error": error})
            # Model lists: a known service, a valid endpoint and a key are checked before any request is sent.
            for invalid, error in [({"provider": "bailian"}, "大模型服务"), ({"provider": "deepseek"}, "API Key"),
                                   ({"provider": "deepseek", "api_key": "bad key"}, "API Key"),
                                   ({"provider": "thirdparty", "base_url": "http://example.com/v1", "api_key": "sk-x"}, "接口地址"),
                                   ({"provider": "thirdparty", "base_url": "https://example.com/v1"}, "API Key")]:
                code, result = request(port, "/api/voice/chat-models", invalid)
                assert code == 400 and error in result["error"], (invalid, result)
            assert request(port, "/api/voice/chat-models", {"provider": "openrouter"}, "text/plain")[0] == 403
            assert request(port, "/api/config/voice", {"input_mode": "hold"}, "text/plain")[0] == 403
            # Only local panel pages may change voice state.
            for evil in [{"Origin": "http://evil.example"}, {"Host": "evil.example:" + str(port)}]:
                assert request(port, "/api/config/voice", {"input_mode": "hold"}, headers=evil)[0] == 403, evil
                assert request(port, "/api/voice/chat/stop", {}, headers=evil)[0] == 403, evil
            assert request(port, "/api/config/voice", {"input_mode": "hold"},
                           headers={"Origin": "http://localhost:" + str(port)})[0] == 200
            # Body limits are inclusive and reject oversized payloads before parsing.
            def padded(json_text, limit):
                raw = json_text.encode()
                return raw[:-1] + b" " * (limit - len(raw)) + b"}"
            assert request(port, "/api/voice/shortcut-recording", body=padded('{"active":false}', 2048))[0] == 200
            assert request(port, "/api/voice/shortcut-recording", body=padded('{"active":false}', 2049))[0] == 403
            assert request(port, "/api/config/voice", body=padded('{"input_mode":"hold"}', 4096))[0] == 200
            assert request(port, "/api/config/voice", body=padded('{"input_mode":"hold"}', 4097))[0] == 403
            assert request(port, "/api/voice/chat-models", body=padded('{"input_mode":"hold"}', 4096))[0] == 400
            assert request(port, "/api/voice/chat-models", body=padded('{"input_mode":"hold"}', 4097))[0] == 403
            # Operations that ignore the body accept requests without JSON content.
            assert request(port, "/api/voice/chat/stop", body=b"", content_type="text/plain")[0] == 200
            assert request(port, "/api/voice/history", content_type="text/plain", method="DELETE")[0] == 200
            # Fields of the removed CosyVoice synthesis are ignored, not errors.
            code, saved = request(port, "/api/config/voice", {"chat_provider": "thirdparty", "chat_model": "llama3",
                                                              "chat_base_url": "http://127.0.0.1:11434/v1",
                                                              "tts_model": "cosyvoice-v3-plus", "tts_voice": "longanyang"})
            assert code == 200 and saved["chat_provider"] == "thirdparty" and saved["chat_model"] == "llama3"
            assert saved["chat_base_url"] == "http://127.0.0.1:11434/v1"
            assert "tts_voice" not in saved and saved["chat_keys"]["thirdparty"] is False and saved["chat_vision"] is False
            voice = request(port, "/api/voice")[1]
            assert voice["model"] == "llama3" and "view_desktop" not in voice["available_tools"]
            # A model that reads images may look at the desktop; another model starts text-only.
            assert request(port, "/api/config/voice", {"chat_vision": True})[1]["chat_vision"] is True
            assert "view_desktop" in request(port, "/api/voice")[1]["available_tools"]
            assert request(port, "/api/config/voice", {"chat_model": "llama3.2"})[1]["chat_vision"] is False
            assert request(port, "/api/config/voice", {"chat_model": "llama3", "chat_vision": True})[1]["chat_vision"] is True
            # Context capacity is retained by unrelated edits, but belongs to the model and endpoint.
            assert request(port, "/api/config/voice", {"chat_context_window": 65536})[1]["chat_context_window"] == 65536
            assert request(port, "/api/config/voice", {"input_mode": "hold"})[1]["chat_context_window"] == 65536
            assert request(port, "/api/config/voice", {"chat_model": "llama3.2"})[1]["chat_context_window"] == 32768
            assert request(port, "/api/config/voice", {"chat_model": "llama3", "chat_context_window": 4096})[1]["chat_context_window"] == 4096
            assert request(port, "/api/config/voice", {"chat_base_url": "http://127.0.0.1:11435/v1"})[1]["chat_context_window"] == 32768
            assert request(port, "/api/config/voice", {"chat_context_window": 10_000_000})[1]["chat_context_window"] == 10_000_000
            # Without a saved key the chat is refused before anything is queued.
            code, result = request(port, "/api/voice/chat", {"text": "你好"})
            assert code == 400 and "API Key" in result["error"], result
            # Another service drops the third-party model and endpoint.
            code, saved = request(port, "/api/config/voice", {"chat_provider": "deepseek"})
            assert code == 200 and saved["chat_provider"] == "deepseek" and saved["chat_model"] == "" and saved["chat_base_url"] == ""
            assert saved["chat_context_window"] == 32768
            code, saved = request(port, "/api/config/voice", {"chat_model": "deepseek-chat", "input_mode": "hold"})
            assert code == 200 and saved["chat_provider"] == "deepseek" and saved["chat_model"] == "deepseek-chat"
            assert saved["chat_context_window"] == 32768
            # The same model id retains vision across services, but not capacity.
            code, saved = request(port, "/api/config/voice", {"chat_context_window": 65536, "chat_vision": True})
            assert code == 200 and saved["chat_context_window"] == 65536 and saved["chat_vision"] is True
            code, saved = request(port, "/api/config/voice", {"chat_provider": "openrouter", "chat_model": " deepseek-chat "})
            assert code == 200 and saved["chat_context_window"] == 32768 and saved["chat_vision"] is True
            assert request(port, "/api/config/voice", {"chat_provider": "deepseek", "chat_model": "deepseek-chat"})[1]["chat_context_window"] == 32768
            code, model = request(port, "/api/voice/speech-model", {"action": "cancel"})
            assert code == 200 and model["state"] == "missing"
            assert request(port, "/api/voice/speech-model", {"action": "format"})[0] == 400
            assert request(port, "/api/voice/speech-model", {"action": "download"}, "text/plain")[0] == 403
            # The chat endpoint has a larger body allowance than the default guard.
            assert request(port, "/api/voice/chat", body=padded('{"input_mode":"hold"}', 8192))[0] == 400
            assert request(port, "/api/voice/chat", body=padded('{"input_mode":"hold"}', 8193))[0] == 403
            contents = Path(profile, "jpet.toml").read_text()
            if not gui:
                assert request(port, "/api/config/other")[1] == {"track": True, "dropfile": True}
                assert re.search(r"^\s*live\s*=\s*false", contents, re.MULTILINE)
                assert re.search(r"""followList\s*=\s*\[\s*["']789["']\s*,\s*["']123["']\s*\]""", contents)
            assert re.search(r'^\s*input_mode\s*=\s*[\"\']hold[\"\']', contents, re.MULTILINE)
            assert re.search(r'^\s*shortcut\s*=\s*[\"\']ControlRight\+Space[\"\']', contents, re.MULTILINE)
            # An empty shortcut restores the default, saved empty so it follows the platform.
            code, saved = request(port, "/api/config/voice", {"shortcut": ""})
            assert code == 200 and saved["shortcut"] == config["shortcut"] and saved["shortcut_default"] is True
            saved_contents = config_path.read_text()
            assert re.search(r'^\s*shortcut\s*=\s*[\"\'][\"\']', saved_contents, re.MULTILINE)
            if not gui:
                # GET reads track first (creates only [other]), then fills in dropfile.
                assert not re.search(r"^\s*track\s*=", saved_contents, re.MULTILINE)
                assert re.search(r"^\s*dropfile\s*=\s*true\s*$", saved_contents, re.MULTILINE)
            assert not re.search(r'^\s*tts_(model|voice)\s*=', contents, re.MULTILINE)
            assert not re.search(r"^\s*(api_key|chat_api_key|provider|engine|has_chat_api_key|has_api_key|workspace_id)\s*=", contents, re.MULTILINE)
            assert re.search(r'^\s*chat_provider\s*=\s*[\"\']deepseek[\"\']', contents, re.MULTILINE)
            assert re.search(r'^\s*chat_context_window\s*=\s*32768\s*$', contents, re.MULTILINE)
            output, errors = process.communicate(timeout=10)
            if process.returncode:
                raise RuntimeError((output + errors).decode(errors="replace")[-2000:])
            print("PASS native startup/exit, voice settings API, persistence, secret redaction and validation")
        finally:
            if process.poll() is None:
                process.terminate()
                process.communicate(timeout=5)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gui", action="store_true", help="Also create the native pet window; requires a display")
    parser.add_argument("--app", type=Path, default=APP, help="Native executable to verify")
    args = parser.parse_args()
    main(args.gui, args.app)
    main(app=args.app, saved_endpoint="https://original.example.org/v1")
