// LittleFS on the "storage" partition (sprite cache from P2 on; empty in P0).
#pragma once
#include <stdbool.h>

#define STORAGE_PATH "/storage"

bool storage_mount(void);  // formats the partition if it cannot be mounted
