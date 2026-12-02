"""验证FFmpeg C API录音和WAV转换；结果保存在Git忽略的workspace。"""
import array
import hashlib
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import time
import wave

exe = Path(sys.argv[1]).resolve()
root = Path(__file__).resolve().parents[1]
work = root / 'workspace' / ('audio-check-' + str(time.time_ns()))
work.mkdir(parents=True)
results = []

def run(args, expected=0):
    """运行测试命令，检查退出码，并记录或返回输出。

    参数：
        args：传给测试程序的参数列表。
        expected：预期退出码。
    返回：
        检查通过后的标准输出文字；部分脚本还合并标准错误。
    """
    result = subprocess.run([str(exe), *map(str, args)], capture_output=True, timeout=30)
    text = (result.stdout + result.stderr).decode('utf-8', errors='replace')
    if result.returncode != expected:
        raise AssertionError(f'{args}: exit={result.returncode}\n{text}')
    return text

def check_wav(path, samples=None, stereo=False):
    # 逐个读取RIFF块，兼容扩展格式；不能假定文件头固定44字节。
    """读取RIFF块，检查WAV格式、样本数量及测试声音。

    参数：
        path：要读取或生成的文件路径，具体用途见功能说明。
        samples：待核对或分析的音频样本；check_wav中表示可选的预期音频帧数。
        stereo：是否核对或生成左右不同的测试音。
    返回：
        实际PCM音频帧数；检查失败抛异常。
    """
    data = path.read_bytes()
    assert data[:4] == b'RIFF' and data[8:12] == b'WAVE'
    assert struct.unpack_from('<I', data, 4)[0] + 8 == len(data)
    offset, fmt, pcm = 12, None, None
    while offset + 8 <= len(data):
        tag, size = struct.unpack_from('<4sI', data, offset)
        payload = data[offset + 8:offset + 8 + size]
        assert len(payload) == size
        if tag == b'fmt ': fmt = payload
        if tag == b'data': pcm = payload
        offset += 8 + size + size % 2
    assert fmt and pcm is not None
    code, channels, rate, byte_rate, align, bits = struct.unpack_from('<HHIIHH', fmt)
    assert (channels, rate, byte_rate, align, bits) == (2, 48000, 192000, 4, 16)
    if code == 65534: assert struct.unpack_from('<I', fmt, 24)[0] == 1
    else: assert code == 1
    count = len(pcm) // align
    if samples is not None: assert count == samples, (count, samples)
    assert len(pcm) % align == 0
    values = array.array('h', pcm)
    assert any(values), 'Unexpected silent output'
    # 这些输入是单声道，扩成双声道后左右应一致。
    if stereo:
        assert values[::2] != values[1::2]
        # 用正向过零次数检查样本是否遗漏、重复或声道读错。
        for channel, frequency in ((0, 440), (1, 880)):
            plane = values[channel::2]
            crossings = sum(a <= 0 < b for a, b in zip(plane, plane[1:]))
            assert abs(crossings - frequency) <= 2, (channel, crossings)
    else:
        assert values[::2] == values[1::2]
    results.append({'file': path.name, 'samples': count, 'seconds': count / 48000})
    return count

# 用44.1kHz分平面float样本验证重采样、PCM编码和封装。
planar = work / '浮点平面样本.wav'
run(['--synthetic', planar])
check_wav(planar, 48000)
stereo = work / 'stereo-planar.wav'
run(['--synthetic-stereo', stereo])
check_wav(stereo, 48000, stereo=True)

# 用16位、24位交错输入检查拆包、解码和重采样。
for width in (2, 3):
    source = work / f'mono{width * 8}.wav'
    raw = b''.join(int(math.sin(2 * math.pi * 440 * i / 44100) * (2 ** (width * 8 - 3))).to_bytes(width, 'little', signed=True)
                   for i in range(44100))
    with wave.open(str(source), 'wb') as out:
        out.setparams((1, width, 44100, 0, 'NONE', 'not compressed'))
        out.writeframes(raw)
    output = work / f'converted{width * 8}.wav'
    run(['--convert', source, output])
    check_wav(output, 48000)

# 检查已有文件保护，以及发布失败后的草稿清理。
before = hashlib.sha256(planar.read_bytes()).digest()
run(['--synthetic', planar], expected=1)
assert hashlib.sha256(planar.read_bytes()).digest() == before
assert not list(work.glob('*.part-*'))
run(['--convert', work / 'missing.wav', work / 'bad.wav'], expected=1)
assert not (work / 'bad.wav').exists()
corrupt = work / 'corrupt.wav'
corrupt.write_bytes(b'This is not a media file')
run(['--convert', corrupt, work / 'corrupt-output.wav'], expected=1)
assert not (work / 'corrupt-output.wav').exists()
run(['--synthetic', work / 'missing-directory' / 'bad.wav'], expected=1)
run(['--cancel-before-start', work / 'cancelled.wav'])
assert not (work / 'cancelled.wav').exists()
assert not list(work.glob('*.part-*'))
report = {'status': 'PASS', 'checks': results,
          'other_checks': ['existing output preserved', 'missing input', 'corrupt input', 'invalid output path', 'pre-start cancellation', 'partial file cleanup']}
(work / 'report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
print(json.dumps(report, ensure_ascii=False, indent=2))
print('Artifacts:', work)
