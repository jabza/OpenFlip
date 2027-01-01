"""Offline unit test of OpenFlip's on-phone WPA2 hook. Only synthetic input."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "native/probe/wifi-connect.c"
MOCK = r"""
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <net/if.h>
#include <netdb.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FILE_NAME "/run/openflip-wifi.conf"
static bool fault(const char *stage) {
    return getenv("FAIL") && !strcmp(getenv("FAIL"), stage);
}
static int fake_open(const char *path, int flags, ...) {
    if (!strcmp(path,"/dev/null")) return open(path, flags);
    if (!strcmp(path,"/sys/class/net/wlan0/carrier")) {
        assert(access("config",F_OK)==-1 && errno==ENOENT);
        int fds[2];
        assert(!pipe(fds));
        static unsigned reads;
        bool up = !fault("wrong-key") && !fault("wpa") && (!fault("lost") || !reads++);
        assert(write(fds[1],up?"1\n":"0\n",2)==2);
        close(fds[1]);
        return fds[0];
    }
    assert(!strcmp(path, FILE_NAME));
    assert(flags == (O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC));
    return open("config", flags, 0600);
}
static int fake_unlink(const char *path) {
    assert(!strcmp(path,FILE_NAME));
    return unlink("config");
}
static int watch_config(int fd, const char *name, unsigned mask) {
    assert(!strcmp(name,FILE_NAME));
    if (fault("watch")) return -1;
    return inotify_add_watch(fd,"config",mask);
}
static pid_t first_child;
static pid_t fake_fork(void) {
    pid_t pid=fork();
    if (!pid) alarm(3);
    if (!first_child) first_child=pid;
    return pid;
}
static int fake_statfs(const char *name, struct statfs *fs) {
    assert(!strcmp(name,"/run"));
    fs->f_type = fault("persistent") ? 0 : TMPFS_MAGIC;
    return 0;
}
static int fake_stat(int fd, struct stat *st) {
    int r = fstat(fd,st);
    st->st_uid = fault("ownership") ? 1 : 0;
    return r;
}
static int fake_exec(const char *file, char *const argv[], char *const env[]) {
    assert(!strcmp(argv[0], file));
    assert(env[0] && !strcmp(env[0],"PATH=/usr/bin:/bin"));
    if (!strcmp(file,"/usr/bin/openflip-lease")) {
        assert(env[1] && !strcmp(env[1],"interface=wlan0") && !env[2]);
        assert(argv[1] && !strcmp(argv[1],"deconfig") && !argv[2]);
        assert(!unlink("attempt"));
        _exit(0);
    }
    assert(!env[1]);
    const char *wpa[] = {"/usr/bin/wpa_supplicant","-D","nl80211","-i","wlan0","-c",FILE_NAME,NULL};
    const char *dhcp[] = {"/usr/bin/udhcpc","-f","-n","-q","-t","6","-T","2","-i","wlan0",
                          "-s","/usr/bin/openflip-lease",NULL};
    bool supp = !strcmp(file,wpa[0]);
    const char **expected = supp ? wpa : dhcp;
    for (int i=0;; i++) {
        if (!expected[i]) { assert(!argv[i]); break; }
        assert(argv[i] && !strcmp(expected[i],argv[i]));
    }
    struct stat null;
    assert(!stat("/dev/null",&null));
    for (int i=0;i<3;i++) {
        struct stat st;
        assert(!fstat(i,&st) && st.st_dev==null.st_dev && st.st_ino==null.st_ino);
    }
    if (supp) {
        if (fault("before-read")) _exit(1);
        struct stat st;
        assert(!lstat("config",&st) && S_ISREG(st.st_mode) && (st.st_mode & 0777)==0600);
        FILE *f = fopen("config","r");
        char buf[300]={0};
        assert(f && fread(buf,1,sizeof(buf)-1,f) == strlen(getenv("WANT")));
        assert(!strcmp(buf,getenv("WANT")));
        fclose(f);
        if (fault("wpa")) _exit(1);
        if (fault("wrong-key")) signal(SIGTERM,SIG_IGN);
        for (;;) pause();
    }
    assert(access("config",F_OK)==-1 && errno==ENOENT);
    int f = open("attempt",O_WRONLY|O_CREAT|O_EXCL,0600);
    assert(f>=0);
    close(f);
    if (fault("slow")) pause();
    _exit(fault("dhcp") ? 1 : 0);
}
static int fake_socket(int domain, int type, int protocol) {
    assert(domain==AF_INET && type==(SOCK_DGRAM|SOCK_CLOEXEC) && !protocol);
    return fault("socket") ? -1 : dup(STDOUT_FILENO);
}
static int fake_ioctl(int fd, unsigned long op, struct ifreq *req) {
    assert(fd>=0 && !strcmp(req->ifr_name,"wlan0"));
    if (op == SIOCGIFFLAGS) {
        req->ifr_flags = fault("down") ? 0 : IFF_UP;
        return 0;
    }
    assert(op == SIOCGIFADDR || op == SIOCGIFNETMASK);
    const char *s = op==SIOCGIFADDR ? getenv("IP") : "255.255.255.0";
    struct sockaddr_in in = {.sin_family=AF_INET};
    assert(inet_pton(AF_INET,s,&in.sin_addr)==1);
    memcpy(&req->ifr_addr,&in,sizeof in);
    return fault("ioctl") ? -1 : 0;
}
static struct addrinfo result;
static int fake_dns(const char *host, const char *service, const struct addrinfo *hint, struct addrinfo **out) {
    assert(!strcmp(host,"www.wikipedia.org") && !service && hint->ai_family==AF_INET &&
           hint->ai_socktype==SOCK_STREAM);
    *out=&result;
    return fault("dns") ? EAI_FAIL : 0;
}
static int fake_clock(clockid_t id, struct timespec *t) {
    static int first=1;
    static int64_t began;
    assert(id==CLOCK_MONOTONIC);
    int r=clock_gettime(id,t);
    if (fault("wrong-key")) {
        int64_t n=(int64_t)t->tv_sec*1000000000 + t->tv_nsec;
        if (first) began=n;
        n=began+(n-began)*40;
        t->tv_sec=n/1000000000;
        t->tv_nsec=n%1000000000;
    } else if (!first && fault("slow")) {
        t->tv_sec+=23;
        t->tv_nsec+=200000000;
        if (t->tv_nsec>=1000000000) { t->tv_sec++; t->tv_nsec-=1000000000; }
    }
    first=0;
    return r;
}
#define geteuid() 0
#define open fake_open
#define inotify_add_watch watch_config
#define fork fake_fork
#define unlink fake_unlink
#define fstat fake_stat
#define statfs(p,fs) fake_statfs(p,fs)
#define socket fake_socket
#define ioctl fake_ioctl
#define execve fake_exec
#define getaddrinfo fake_dns
#define freeaddrinfo(r) assert((r)==&result)
#define clock_gettime fake_clock
#define main connect_main
#include "wifi-connect.c"
#undef main
#undef unlink
int main(int argc, char **argv) {
    int rc=connect_main(argc,argv);
    // Success leaves exactly the live foreground supplicant to init. Every
    // failure must already have stopped and reaped every child process.
    if (!rc) {
        int status;
        assert(first_child>0 && waitpid(-1,&status,WNOHANG)==0);
        kill(first_child,SIGKILL);
        assert(waitpid(first_child,&status,0)==first_child && WIFSIGNALED(status));
        assert(!unlink("attempt"));
    }
    assert(waitpid(-1,NULL,WNOHANG)==-1 && errno==ECHILD);
    return rc;
}
"""

SSID = b"Example"
PHRASE = b"synthetic only"


def record(ssid=SSID, phrase=PHRASE):
    return f"OPENFLIP_JOIN {ssid.hex()} {phrase.hex()}\n".encode()


class Association(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        tmp = tempfile.TemporaryDirectory(prefix="wifi-connect-")
        cls.addClassCleanup(tmp.cleanup)
        cls.root = Path(tmp.name)
        mock = cls.root / "test.c"
        mock.write_text(MOCK)
        cls.exe = cls.root / "test"
        flags = ["cc", "-std=c11", "-Os", "-Wall", "-Wextra", "-Werror"]
        subprocess.run([*flags, "-D_FILE_OFFSET_BITS=64", "-D_TIME_BITS=64", "-fsyntax-only", SOURCE],
                       check=True)
        subprocess.run([*flags, "-I", SOURCE.parent, mock, "-o", cls.exe], check=True)

    def setUp(self):
        self.dir = Path(self.enterContext(tempfile.TemporaryDirectory(dir=self.root)))
        self.config = self.dir / "config"

    def run_case(self, code, *, data=None, ssid=SSID, phrase=PHRASE, fail="", ip="192.168.5.10",
                 args=(), existing=False):
        want = (f'network={{\nssid={ssid.hex()}\nproto=RSN\nkey_mgmt=WPA-PSK\n'
                f'pairwise=CCMP\ngroup=CCMP\npsk="{phrase.decode("ascii")}"\n}}\n')
        proc = subprocess.run([self.exe, *args], cwd=self.dir, capture_output=True, timeout=3,
                              env=dict(WANT=want, FAIL=fail, IP=ip),
                              input=record(ssid, phrase) if data is None else data)
        self.assertEqual((proc.returncode, proc.stdout, proc.stderr), (code, b"", b""))
        if not existing:
            self.assertEqual(list(self.dir.iterdir()), [])

    def test_complete(self):
        self.run_case(0)
        self.run_case(0, ssid=b"\x00", phrase=b"12345678")
        self.run_case(0, ssid=bytes(range(32)), phrase=b"~"*63)
        self.run_case(0, ssid=b"non-ascii \xf0\x9f\x8c\x8e", phrase=b'  spaces \\ quote "x" #  ')
        self.run_case(0, phrase=b'quote at the end"')

    def test_invalid_record(self):
        line = record()
        for bad in (b"", line[:-1], line+b"\n", line+line, line+b"\x00", line.upper(),
                    line.replace(b" ",b"  "), line.replace(b" ",b"\t"), line[:-1]+b"\r\n",
                    b"OPENFLIP_JOIN 1735689600 00 "+b"0"*64+b"\n", line[:17]+b"\x00"+line[18:],
                    record(b""), record(b"x"*33), record(phrase=b"0"*7), record(phrase=b"0"*64),
                    record(phrase=b"\r"*8), record(phrase=b"\xff"*9), record(phrase=b"\x7f"*9),
                    record(phrase=b'unsafe"#case'), b"OPENFLIP_JOIN 0 "+b"a"*16+b"\n",
                    b"OPENFLIP_JOIN 01 "+b"0"*17+b"\n", b"x"*1000):
            self.run_case(1, data=bad)
        self.run_case(1, args=("extra",))

    def test_no_replacement_or_symlink_following(self):
        old = self.dir / "old"
        old.write_text("untouched")
        self.config.symlink_to(old)
        self.run_case(3, existing=True)
        self.assertTrue(self.config.is_symlink())
        self.config.unlink()
        self.config.write_text("previous")
        self.run_case(3, existing=True)
        self.assertEqual(self.config.read_text(), "previous")
        self.assertEqual(old.read_text(), "untouched")

    def test_failures(self):
        for code, stage in [(3,"persistent"),(3,"ownership"),(3,"watch"),(4,"before-read"),
                            (4,"wpa"),(4,"wrong-key"),(4,"lost"),(5,"dhcp"),(6,"socket"),
                            (6,"ioctl"),(6,"down"),(7,"dns"),(8,"slow")]:
            with self.subTest(stage=stage):
                self.run_case(code, fail=stage)

    def test_invalid_address(self):
        for ip in ("0.0.0.0", "127.0.0.1", "169.254.1.3", "230.0.0.7", "10.0.0.0", "10.0.0.255"):
            self.run_case(6, ip=ip)


if __name__ == "__main__":
    unittest.main()
