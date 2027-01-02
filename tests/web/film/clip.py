# A film whose pictures carry their number as 10 bars. 426x240, H.264 with B-frames like YouTube's.
import subprocess, sys
import numpy as np
W, H, N, FPS = 426, 240, 300, 30
p = subprocess.Popen(["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{W}x{H}", "-r", str(FPS), "-i", "-",
    "-f", "lavfi", "-i", f"sine=440:duration={N/FPS}", "-c:v", "libx264", "-profile:v", "main", "-bf", "2", "-pix_fmt", "yuv420p", "-g", "60",
    "-b:v", "300k", "-c:a", "aac", "-shortest", "-movflags", "+faststart", sys.argv[1]], stdin=subprocess.PIPE)
yy, xx = np.mgrid[0:H, 0:W]
for n in range(N):
    f = np.zeros((H, W, 3), np.uint8)
    f[..., 0] = xx * 255 // W
    f[..., 1] = yy * 255 // H
    f[..., 2] = (n * 4) % 256
    for b in range(10):
        x0 = 13 + b * 40
        f[20:80, x0:x0 + 40] = 255 if n >> (9 - b) & 1 else 40
    f[120:180, (n * 5) % (W - 40):(n * 5) % (W - 40) + 40] = (255, 255, 0)
    p.stdin.write(f.tobytes())
p.stdin.close()
p.wait()
