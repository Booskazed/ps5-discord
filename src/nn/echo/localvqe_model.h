// SPDX-License-Identifier: Apache-2.0
// Stands in for LocalVQE's own header: the same data, read from a flat file, without ggml.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
struct NpyArray { std::vector<float> data; std::vector<int64_t> shape; };
struct localvqe_hparams { int n_freq_bins, dmax, align_hidden, kernel_size_h, kernel_size_w; float power_law_c; std::vector<int> mic_channels, far_channels; };
struct localvqe_model { localvqe_hparams hparams; std::map<std::string, NpyArray> tensors; };
