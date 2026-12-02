"""发布测试自有色块窗口，用 Edge 验证实际接收的 WebRTC 画面。"""
import argparse
import json
from pathlib import Path
import re
import socket
import subprocess
import time
from urllib.request import ProxyHandler, build_opener

from websocket import WebSocketException, create_connection


ROOT = Path(__file__).resolve().parents[1]
WATCH = 'http://127.0.0.1:18889/miniclip-screen/'
OPENER = build_opener(ProxyHandler({}))
COLORS = [(230, 30, 20), (20, 220, 40), (30, 40, 230), (220, 220, 220)]


def read_url(url):
    """读取本机 HTTP 响应。参数为 URL。返回响应字节。"""
    with OPENER.open(url, timeout=2) as response:
        return response.read()


def wait_for(read, timeout=10):
    """等待回调返回有效结果。参数为回调和秒数。返回回调的结果。"""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            value = read()
            if value:
                return value
        except OSError:
            pass
        time.sleep(.1)
    raise TimeoutError('Local WebRTC readiness check timed out')


def stop_process(process):
    """回收测试启动的子进程。参数为进程对象。无返回值。"""
    if process.poll() is None:
        process.terminate()
        process.wait(timeout=10)


def observe_browser(profile):
    """读取实际视频画面及四个色块。参数为测试浏览器目录。返回帧、尺寸和颜色观测。"""
    def find_page():
        """找到测试播放页。无参数。返回该页的调试端点信息。"""
        lines = (profile / 'DevToolsActivePort').read_text().splitlines()
        if not lines:
            return None
        port = lines[0]
        return next((page for page in json.loads(read_url(f'http://127.0.0.1:{port}/json/list'))
                     if page['url'] == WATCH), None)

    page = wait_for(find_page)
    ws = create_connection(page['webSocketDebuggerUrl'], timeout=3, suppress_origin=True)
    script = """(() => {
        const v = document.querySelector('video');
        if (!v || v.videoWidth !== 128 || v.videoHeight !== 96) return null;
        const frames = v.getVideoPlaybackQuality().totalVideoFrames;
        if (frames < 10) return null;
        const c = document.createElement('canvas');
        c.width = 128;
        c.height = 96;
        const ctx = c.getContext('2d');
        ctx.drawImage(v, 0, 0);
        const colors = [[8, 8], [120, 8], [8, 88], [120, 88]]
            .map(([x, y]) => Array.from(ctx.getImageData(x, y, 1, 1).data).slice(0, 3));
        return {frames, width: v.videoWidth, height: v.videoHeight, seconds: v.currentTime, colors};
    })()"""

    def sample_video():
        """采样解码后画面。无参数。返回当前浏览器视频观测或空值。"""
        ws.send(json.dumps({'id': 1, 'method': 'Runtime.evaluate',
                            'params': {'expression': script, 'returnByValue': True}}))
        while True:
            message = json.loads(ws.recv())
            if message.get('id') == 1:
                result = message.get('result', {})
                if 'exceptionDetails' in result:
                    raise RuntimeError(str(result['exceptionDetails']))
                return result.get('result', {}).get('value')

    try:
        observation = wait_for(sample_video)
        matches = sum(all(abs(actual - expected) <= 40 for actual, expected in zip(color, target))
                      for color, target in zip(observation['colors'], COLORS))
        assert observation['seconds'] > 0 and matches >= 3, observation
        return observation
    finally:
        ws.close()


def close_browser(profile, process):
    """关闭本测试的独立浏览器。参数为独立目录和启动进程。无返回值。"""
    try:
        port, path = (profile/'DevToolsActivePort').read_text().splitlines()[:2]
        ws = create_connection(f'ws://127.0.0.1:{port}{path}', timeout=2, suppress_origin=True)
        try:
            ws.send(json.dumps({'id': 1, 'method': 'Browser.close'}))
        finally:
            ws.close()
    except (OSError, ValueError, WebSocketException):
        stop_process(process)


def verify_once(args, folder, server_log, attempt):
    """运行一次开播、浏览器检查与正常停止。返回发送统计和浏览器观测。"""
    sender_log = folder / f'sender-{attempt}.log'
    with sender_log.open('wb') as output:
        sender = subprocess.Popen([str(args.lifecycle), '--test-screen-live'],
                                  stdout=output, stderr=subprocess.STDOUT)
        try:
            def publishing():
                """确认服务端上线。无参数。发布到测试路径后返回真。"""
                if sender.poll() is not None:
                    raise RuntimeError(sender_log.read_text(encoding='utf-8', errors='replace'))
                return server_log.read_text(encoding='utf-8').count("is publishing to path 'miniclip-screen'") >= attempt

            if server_log is not None:
                wait_for(publishing)
            profile = folder / f'edge-{attempt}'
            browser = subprocess.Popen([str(args.browser), '--headless=new', '--disable-gpu',
                                        '--no-first-run', '--autoplay-policy=no-user-gesture-required',
                                        '--remote-debugging-port=0', f'--user-data-dir={profile}', WATCH],
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                                       creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                observation = observe_browser(profile)
                assert sender.wait(timeout=25) == 0, sender_log.read_text(encoding='utf-8', errors='replace')
            finally:
                close_browser(profile, browser)
        finally:
            stop_process(sender)
    log = sender_log.read_text(encoding='utf-8', errors='replace')
    line = next(line for line in log.splitlines() if line.startswith('SCREEN_LIVE '))
    return {'publisher': dict(re.findall(r'(\w+)=(\S+)', line)), 'browser': observation,
            'cleanup_warning': 'Failed to dispose resource' in log}


def main():
    """在临时本机服务两次发布，检查关闭服务后的报错。参数从命令行读取。返回退出状态。"""
    parser = argparse.ArgumentParser(description=__doc__)
    server_mode = parser.add_mutually_exclusive_group(required=True)
    server_mode.add_argument('--server', type=Path)
    server_mode.add_argument('--reuse-server', action='store_true',
                             help='Use the existing local MediaMTX with the miniclip-screen path')
    parser.add_argument('--lifecycle', type=Path, required=True)
    parser.add_argument('--browser', type=Path, required=True)
    args = parser.parse_args()
    for executable in (args.server, args.lifecycle, args.browser):
        if executable is not None and not executable.is_file():
            parser.error(f'Missing executable: {executable}')
    if args.server:
        with socket.socket() as probe:
            probe.settimeout(.5)
            if probe.connect_ex(('127.0.0.1', 18889)) == 0:
                parser.error('Port 18889 is occupied. Use --reuse-server with compatible MediaMTX.')

    folder = ROOT / 'workspace' / f'screen-live-{time.time_ns()}'
    folder.mkdir(parents=True)
    server_log = folder / 'mediamtx.log'
    report = {'passed': False, 'runs': [], 'reused_server': args.reuse_server}
    try:
        if args.reuse_server:
            wait_for(lambda: read_url(WATCH))
            for attempt in (1, 2):
                report['runs'].append(verify_once(args, folder, None, attempt))
        else:
            with server_log.open('wb') as output:
                server = subprocess.Popen([str(args.server), str(ROOT / 'labs/webrtc/mediamtx-local.yml')],
                                          stdout=output, stderr=subprocess.STDOUT,
                                          creationflags=subprocess.CREATE_NO_WINDOW)
                try:
                    wait_for(lambda: read_url(WATCH))
                    for attempt in (1, 2):
                        report['runs'].append(verify_once(args, folder, server_log, attempt))
                finally:
                    stop_process(server)
            unavailable = subprocess.run([str(args.lifecycle), '--test-screen-live'], capture_output=True,
                                         encoding='utf-8', errors='replace', timeout=15)
            report['unavailable'] = {'exit': unavailable.returncode, 'error': unavailable.stderr}
            assert unavailable.returncode == 1 and '本机直播连接失败' in unavailable.stderr, unavailable.stderr
        report['passed'] = True
    finally:
        (folder / 'report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
        print('Report:', folder / 'report.json')


if __name__ == '__main__':
    main()
