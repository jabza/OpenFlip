// What the PC build, the simulator and the tests can set.
#pragma once
#include <stdbool.h>
__attribute__((weak)) void fake_find(bool works);   // false: as without a connection
