// Protocol v1 (docs/PLAN.md): host -> device JSON text frames into pet_model.
#pragma once
#include <stddef.h>

// Parse one text frame and apply it to pet_model under its lock. Handles state, care, pets and
// settings; only the fields present change. Unknown types and malformed JSON are ignored.
// Returns the message type for logging ("?" if none).
const char *proto_apply(const char *text, size_t len);
