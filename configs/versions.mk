# Newer versions than Buildroot 2026.11 has. Their hashes and patches are in
# board/nokia-beatles/wpe-patches. Drop a line when Buildroot catches up.

# Buildroot's 2.76.0 is from 2023. 2.90.1 closes several security holes and no
# longer reads all certificates again for every connection.
override GLIB_NETWORKING_VERSION_MAJOR = 2.90
override GLIB_NETWORKING_VERSION = 2.90.1
