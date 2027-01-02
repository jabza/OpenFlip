"""The torch's 150 kHz, worked out by the kernel's own functions.

usage: python3 tests/torch-clock.py LINUX    (patched sources of scripts/handset-kernel.py)
"""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

SOURCE = (Path(sys.argv[1]) / 'drivers/clk/qcom/clk-rcg2.c').read_text()
HEAD = r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define BIT(n) (1u << (n))
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
struct freq_tbl { unsigned long freq; u8 src, pre_div; u16 m, n; };
static unsigned long gcd(unsigned long a, unsigned long b) { while (b) { unsigned long t = a % b; a = b; b = t; } return a; }
static u64 div64_u64(u64 a, u64 b) { return a / b; }
#define mult_frac(x, n, d) ((x) / (d) * (n) + (x) % (d) * (n) / (d))
'''
MAIN = r'''
/* clk_rcg2_determine_gp_rate() and then what the clock framework does with the answer. */
static unsigned long ask(unsigned long parent, unsigned long rate)
{
    struct freq_tbl f = {0};
    clk_rcg2_calc_mnd(parent, rate, &f, BIT(8) - 1, (BIT(5) - 1) / 2);
    convert_to_reg_val(&f);
    return calc_rate(parent, f.m, f.n, f.n, f.pre_div);
}
int main(int count, char **word)
{
    unsigned long parent = atol(word[1]), rate = ask(parent, atol(word[2]));
    printf("%lu\n", ask(parent, rate));
    return count != 3;
}
'''


def function(name):
    """From its first line, or the line with only its type, to the brace at the start of a line."""
    return re.search(rf'^static [^;{{}}*@]*\b{name}\([^;{{}}]*\)\n{{\n.*?^}}\n', SOURCE, re.M | re.S)[0]


with tempfile.TemporaryDirectory() as directory:
    program = Path(directory) / 'clock'
    text = HEAD + ''.join(map(function, ('convert_to_reg_val', 'calc_rate', 'clk_rcg2_split_div', 'clk_rcg2_calc_mnd'))) + MAIN
    subprocess.run(['cc', '-x', 'c', '-o', program, '-'], input=text, text=True, check=True)
    for parent, rate, expected in ((19200000, 150000, 150000), (19200000, 1000000, 1000000), (19200000, 20000, 20000)):
        got = int(subprocess.run([program, str(parent), str(rate)], capture_output=True, text=True, check=True).stdout)
        if abs(got - expected) > expected / 20:
            sys.exit(f'{got} Hz instead of {expected}')
print('OPENFLIP_TORCH_CLOCK_OK')
