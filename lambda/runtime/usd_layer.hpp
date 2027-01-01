#pragma once
#include "../lambda-data.hpp"

struct StrBuf;
struct Input;

// Both native acquisition and Script decoding use the same schema output.
Item decode_usdc_layer(Input* destination, Item layout);

// Text layers retain their original source. Structured layers serialize on demand.
bool format_runtime_usd(Item root, bool package, StrBuf* out, const char** error);
bool format_runtime_usdc(Item root, StrBuf* out);
