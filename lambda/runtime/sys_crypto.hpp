#pragma once
#include <stddef.h>
#include "lib/uuid.h"

// OS-seeded bytes shared by identifiers and WebSocket nonces/masking keys.
bool crypto_random(unsigned char* out, size_t length);
bool crypto_random_uuid(char out[UUID_STR_LEN]);
