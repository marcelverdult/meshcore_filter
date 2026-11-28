#pragma once

// Only the Stream mock, for the native_crypto env: that env builds src/Utils.cpp against the real SHA256.h and AES.h of
// rweather/Crypto, which -I test/mocks would shadow with the fake ones. Utils.h includes <Stream.h> and nothing more.
#include "../mocks/Stream.h"
