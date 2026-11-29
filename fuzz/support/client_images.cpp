// SPDX-License-Identifier: AGPL-3.0-or-later
// Link-only adapters for Client::fetch_images. The JSON harness never calls it;
// fail immediately if a future harness change accidentally reaches image I/O.
#include <cstdlib>
#include "discord/stickers.hpp"
#include "third_party/stb/stb_image.h"

extern "C" stbi_uc *stbi_load_from_memory(const stbi_uc *, int, int *, int *, int *, int)
{
    std::abort();
}

extern "C" void stbi_image_free(void *)
{
    std::abort();
}

namespace discord {
bool render_lottie(const std::string &, int, FrameSheet &, int)
{
    std::abort();
}
bool decode_gif(const std::string &, FrameSheet &)
{
    std::abort();
}
}
