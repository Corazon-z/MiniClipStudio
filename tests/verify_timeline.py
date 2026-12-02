"""生成、调序和裁剪双片段，独立解码核对画面切点和原声边界。"""

import argparse
from array import array
from pathlib import Path
import json
import math
import subprocess
import time


def run(command):
    """运行测试程序。command 为参数列表，成功返回标准输出字节。"""
    result = subprocess.run([str(part) for part in command], capture_output=True, timeout=45)
    if result.returncode:
        raise RuntimeError(f"{command}: {result.stderr.decode('utf-8', errors='replace')}")
    return result.stdout


def decode_video(ffmpeg, path):
    """输入 FFmpeg 和作品路径，返回按解码顺序排列的 YUV420P 字节。"""
    return run([ffmpeg, '-v', 'error', '-i', path, '-map', '0:v:0', '-fps_mode', 'passthrough',
                '-pix_fmt', 'yuv420p', '-f', 'rawvideo', 'pipe:1'])


def decode_audio(ffmpeg, path):
    """输入 FFmpeg 和作品路径，返回 48 kHz 的双声道 PCM 样本。"""
    pcm = array('h')
    pcm.frombytes(run([ffmpeg, '-v', 'error', '-i', path, '-map', '0:a:0', '-ac', '2', '-ar', '48000',
                       '-c:a', 'pcm_s16le', '-f', 's16le', 'pipe:1']))
    return pcm


def verify(lifecycle, ffmpeg, folder):
    """生成并解码时间轴作品。参数为测试程序、解码工具和目录，返回检查报告。"""
    report = {}
    report['core'] = run([lifecycle, '--test-timeline', folder]).decode('utf-8').strip()
    output = folder / '成片.mp4'
    info = json.loads(run([lifecycle, '--inspect-export', output]))
    assert info['video_frames'] == 52, info
    assert abs(info['video_end'] - 52 / 30) < 1 / 90000, info
    assert abs(info['audio_end'] - 52 / 30) < 1 / 48000, info
    raw_video = decode_video(ffmpeg, output)
    plane_size = 64 * 48
    frame_bytes = plane_size * 3 // 2
    assert len(raw_video) == 52 * frame_bytes, len(raw_video)
    luma = [sum(raw_video[start:start + plane_size]) / plane_size
            for start in range(0, len(raw_video), frame_bytes)]
    assert luma[0] > 90 and luma[26] - luma[27] > 55, (luma[0], luma[26], luma[27])

    pcm = decode_audio(ffmpeg, output)
    left = pcm[::2]
    assert 83200 <= len(left) < 83200 + 1024, len(left)
    with_audio = left[5000:40000]
    after_cut = left[47000:80000]
    rising = sum(a <= 0 < b for a, b in zip(with_audio, with_audio[1:]))
    freq = rising * 48000 / len(with_audio)
    tone_rms = math.sqrt(sum(v * v for v in with_audio) / len(with_audio))
    silent_rms = math.sqrt(sum(v * v for v in after_cut) / len(after_cut))
    assert abs(freq - 880) < 8 and tone_rms > 1000 and silent_rms < 10, (freq, tone_rms, silent_rms)
    split = folder / '只分割未删减.mp4'
    assert raw_video == decode_video(ffmpeg, split), 'Split changed decoded pictures'
    assert pcm == decode_audio(ffmpeg, split), 'Split changed decoded samples'
    moved = folder / '调序后.mp4'
    moved_video = decode_video(ffmpeg, moved)
    assert len(moved_video) == len(raw_video), len(moved_video)
    last_dark = sum(moved_video[24 * frame_bytes:24 * frame_bytes + plane_size]) / plane_size
    first_bright = sum(moved_video[25 * frame_bytes:25 * frame_bytes + plane_size]) / plane_size
    assert first_bright - last_dark > 15, (last_dark, first_bright)
    moved_left = decode_audio(ffmpeg, moved)[::2]
    assert 83200 <= len(moved_left) < 83200 + 1024, len(moved_left)
    assert max(abs(value) for value in moved_left[5000:36000]) < 10, 'Moved opening should be silent'
    assert max(abs(value) for value in moved_left[45000:80000]) > 1000, 'Moved ending should contain the tone'

    trimmed = folder / '裁剪后.mp4'
    trimmed_info = json.loads(run([lifecycle, '--inspect-export', trimmed]))
    assert trimmed_info['video_frames'] == 46, trimmed_info
    assert abs(trimmed_info['video_end'] - 46 / 30) < 1 / 90000, trimmed_info
    assert abs(trimmed_info['audio_end'] - 46 / 30) < 1 / 48000, trimmed_info
    trimmed_video = decode_video(ffmpeg, trimmed)
    assert len(trimmed_video) == 46 * frame_bytes, len(trimmed_video)
    trimmed_luma = [sum(trimmed_video[start:start + plane_size]) / plane_size
                    for start in range(0, len(trimmed_video), frame_bytes)]
    assert trimmed_luma[20] - trimmed_luma[21] > 15, (trimmed_luma[20], trimmed_luma[21])
    trimmed_left = decode_audio(ffmpeg, trimmed)[::2]
    assert 73600 <= len(trimmed_left) < 73600 + 1024, len(trimmed_left)
    assert max(abs(value) for value in trimmed_left[5000:29000]) > 1000, 'Trimmed opening should contain the tone'
    assert max(abs(value) for value in trimmed_left[36000:70000]) < 10, 'Trimmed ending should be silent'
    report.update(inspection=info, cut_seconds=0.9, before_cut_y=luma[26], at_cut_y=luma[27],
                  audio_tone_hz=round(freq, 2), tone_rms=round(tone_rms, 2), silence_rms=round(silent_rms, 2),
                  split_same_decoded_media=True, reordered_cut_seconds=round(25 / 30, 6),
                  trimmed_cut_seconds=0.7, trimmed_inspection=trimmed_info)
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--lifecycle', required=True, type=Path)
    parser.add_argument('--ffmpeg', type=Path, default=Path('ffmpeg'))
    args = parser.parse_args()
    work = Path(__file__).resolve().parents[1] / 'workspace' / f'timeline-check-{time.time_ns()}'
    report = verify(args.lifecycle, args.ffmpeg, work)
    (work / 'report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps(report, ensure_ascii=False, indent=2))
    print('Timeline artifacts:', work)
