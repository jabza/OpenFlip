/* Harness for the actual ACM receiver. The process has only a pseudoterminal
 * on stdin. No privilege, block-device access or real mount is required. */
#include "../native/probe/web-ram.c"

static bool reject_mount;

static bool check_image(int fd)
{
    int seals = F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL;
    struct stat st;
    if (fstat(fd, &st) || st.st_size != OPENFLIP_WEB_BYTES ||
        fcntl(fd, F_GET_SEALS) != seals || pwrite(fd, "X", 1, 0) != -1 || errno != EPERM)
        return false;
    puts("OPENFLIP_WEB_SEALED");
    return !reject_mount;
}

int main(int argc, char **argv)
{
    if (argc != 2 || !isatty(STDIN_FILENO) ||
        fcntl(STDIN_FILENO, F_SETFL, O_NONBLOCK)) return 2;
    reject_mount = !strcmp(argv[1], "reject-mount");
    return !session(STDIN_FILENO, false, check_image);
}
