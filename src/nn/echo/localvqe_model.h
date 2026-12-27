// SPDX-License-Identifier: Apache-2.0
// Stands in for LocalVQE's own header: the same data, read from a flat file, without ggml.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
// A vector cannot say that there is no memory, it ends the program. So aec_open() asks for blocks that are surely
// large enough, and everything the model has lives in there; nothing is given back piece by piece.
struct block { char *at, *end; };
extern block *room; // the block in use, while a model is opened
void *take(size_t bytes);
template <class T> struct in_block {
    using value_type = T;
    in_block() = default;
    template <class U> in_block(const in_block<U> &) {}
    T *allocate(size_t n) { return static_cast<T *>(take(n * sizeof(T))); }
    void deallocate(T *, size_t) {}
    bool operator==(const in_block &) const { return true; }
};
template <class T> using vec = std::vector<T, in_block<T>>;
using str = std::basic_string<char, std::char_traits<char>, in_block<char>>;
struct NpyArray { vec<float> data; vec<int64_t> shape; };
using tensor_map = std::map<str, NpyArray, std::less<str>, in_block<std::pair<const str, NpyArray>>>;
struct localvqe_hparams { int n_freq_bins, dmax, align_hidden, kernel_size_h, kernel_size_w; float power_law_c; vec<int> mic_channels, far_channels; };
struct localvqe_model { localvqe_hparams hparams; tensor_map tensors; };
