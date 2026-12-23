#include "lume/cuda_dsp.hpp"

#include <cuda_runtime.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace lume::cuda_backend {
namespace {

__global__ void k_woodworth_spatialize_3d(
    const float* __restrict__ near_ch,
    const float* __restrict__ far_ch,
    const float* __restrict__ pinna_ch,
    size_t num_frames,
    float itd_samples,
    bool right_ear_closer,
    float wet,
    kernels::ReflectionTap t0,
    kernels::ReflectionTap t1,
    kernels::ReflectionTap t2,
    kernels::ReflectionTap t3,
    kernels::ReflectionTap t4,
    float* __restrict__ out_l,
    float* __restrict__ out_r) {
    const kernels::ReflectionTap taps[5] = {t0, t1, t2, t3, t4};
    size_t idx = static_cast<size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    size_t stride = static_cast<size_t>(gridDim.x) * blockDim.x;
    for (size_t i = idx; i < num_frames; i += stride) {
        float l = 0.0f;
        float r = 0.0f;
        kernels::woodworth_binaural_frame(
            near_ch, far_ch, pinna_ch, num_frames, i,
            itd_samples, right_ear_closer, wet, taps, l, r);
        out_l[i] = l;
        out_r[i] = r;
    }
}

__global__ void k_spectrum_64bin_shared(
    const float* __restrict__ mono_input,
    size_t window_len,
    float sample_rate,
    float* __restrict__ out_bins_db) {
    __shared__ float s_win[kernels::kSpectrumWindow];
    for (size_t i = threadIdx.x; i < window_len; i += blockDim.x) {
        float hann = 0.5f * (1.0f - cosf(2.0f * kernels::kPiF * static_cast<float>(i) /
                                         static_cast<float>(window_len - 1)));
        s_win[i] = mono_input[i] * hann;
    }
    __syncthreads();

    size_t bin = static_cast<size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    if (bin < kernels::kSpectrumBins) {
        out_bins_db[bin] = kernels::compute_log_spectrum_bin_db(s_win, window_len, sample_rate, bin);
    }
}

__global__ void k_zoe_shimmer_fuse(
    const float* __restrict__ dry_x,
    const float* __restrict__ tract_reson,
    const float* __restrict__ voiced_gate,
    size_t num_frames,
    float sample_rate,
    float* __restrict__ out_fused) {
    size_t idx = static_cast<size_t>(blockIdx.x) * blockDim.x + threadIdx.x;
    size_t stride = static_cast<size_t>(gridDim.x) * blockDim.x;
    for (size_t i = idx; i < num_frames; i += stride) {
        out_fused[i] = kernels::zoe_shimmer_fuse_sample(
            dry_x[i], tract_reson[i], voiced_gate[i], i, sample_rate);
    }
}

}  // namespace

bool query_cuda_device(ComputeBackendInfo& info) {
    int count = 0;
    if (cudaGetDeviceCount(&count) != cudaSuccess || count <= 0) {
        return false;
    }
    cudaDeviceProp prop{};
    if (cudaGetDeviceProperties(&prop, 0) != cudaSuccess) {
        return false;
    }
    info.cuda_driver_present = true;
    info.cuda_device_active = true;
    info.cuda_device_count = count;
    info.device_name = prop.name;
    info.compute_major = prop.major;
    info.compute_minor = prop.minor;
    info.vram_bytes = prop.totalGlobalMem;
    info.active_backend = std::string("NVIDIA CUDA (") + prop.name + ")";
    return true;
}

bool run_cuda_woodworth_3d(
    const float* near_ch,
    const float* far_ch,
    const float* pinna_ch,
    size_t num_frames,
    float itd_samples,
    bool right_ear_closer,
    float wet,
    const kernels::ReflectionTap taps[5],
    float* out_l,
    float* out_r) {
    if (num_frames == 0) return true;
    float *d_near = nullptr, *d_far = nullptr, *d_pinna = nullptr, *d_l = nullptr, *d_r = nullptr;
    size_t bytes = num_frames * sizeof(float);
    auto cleanup = [&]() {
        if (d_near) cudaFree(d_near);
        if (d_far) cudaFree(d_far);
        if (d_pinna) cudaFree(d_pinna);
        if (d_l) cudaFree(d_l);
        if (d_r) cudaFree(d_r);
    };
    if (cudaMalloc(&d_near, bytes) != cudaSuccess ||
        cudaMalloc(&d_far, bytes) != cudaSuccess ||
        cudaMalloc(&d_pinna, bytes) != cudaSuccess ||
        cudaMalloc(&d_l, bytes) != cudaSuccess ||
        cudaMalloc(&d_r, bytes) != cudaSuccess) {
        cleanup();
        return false;
    }
    if (cudaMemcpy(d_near, near_ch, bytes, cudaMemcpyHostToDevice) != cudaSuccess ||
        cudaMemcpy(d_far, far_ch, bytes, cudaMemcpyHostToDevice) != cudaSuccess ||
        cudaMemcpy(d_pinna, pinna_ch, bytes, cudaMemcpyHostToDevice) != cudaSuccess) {
        cleanup();
        return false;
    }

    unsigned int threads = 256;
    unsigned int blocks = static_cast<unsigned int>(std::min<size_t>((num_frames + threads - 1) / threads, 1024));
    k_woodworth_spatialize_3d<<<blocks, threads>>>(
        d_near, d_far, d_pinna, num_frames, itd_samples, right_ear_closer, wet,
        taps[0], taps[1], taps[2], taps[3], taps[4], d_l, d_r);

    bool ok = (cudaGetLastError() == cudaSuccess) &&
              (cudaMemcpy(out_l, d_l, bytes, cudaMemcpyDeviceToHost) == cudaSuccess) &&
              (cudaMemcpy(out_r, d_r, bytes, cudaMemcpyDeviceToHost) == cudaSuccess);
    cleanup();
    return ok;
}

bool run_cuda_spectrum_64bins(
    const float* mono_window,
    size_t window_len,
    float sample_rate,
    std::array<float, kernels::kSpectrumBins>& out_bins_db) {
    float *d_in = nullptr, *d_out = nullptr;
    size_t in_bytes = window_len * sizeof(float);
    size_t out_bytes = kernels::kSpectrumBins * sizeof(float);
    if (cudaMalloc(&d_in, in_bytes) != cudaSuccess || cudaMalloc(&d_out, out_bytes) != cudaSuccess) {
        if (d_in) cudaFree(d_in);
        if (d_out) cudaFree(d_out);
        return false;
    }
    bool ok = false;
    if (cudaMemcpy(d_in, mono_window, in_bytes, cudaMemcpyHostToDevice) == cudaSuccess) {
        k_spectrum_64bin_shared<<<1, 64>>>(d_in, window_len, sample_rate, d_out);
        ok = (cudaGetLastError() == cudaSuccess) &&
             (cudaMemcpy(out_bins_db.data(), d_out, out_bytes, cudaMemcpyDeviceToHost) == cudaSuccess);
    }
    cudaFree(d_in);
    cudaFree(d_out);
    return ok;
}

bool run_cuda_zoe_shimmer_fuse(
    const float* dry_mono,
    const float* tract_reson,
    const float* voiced_gate,
    size_t num_frames,
    float sample_rate,
    float* out_fused) {
    if (num_frames == 0) return true;
    float *d_dry = nullptr, *d_tract = nullptr, *d_gate = nullptr, *d_out = nullptr;
    size_t bytes = num_frames * sizeof(float);
    auto cleanup = [&]() {
        if (d_dry) cudaFree(d_dry);
        if (d_tract) cudaFree(d_tract);
        if (d_gate) cudaFree(d_gate);
        if (d_out) cudaFree(d_out);
    };
    if (cudaMalloc(&d_dry, bytes) != cudaSuccess ||
        cudaMalloc(&d_tract, bytes) != cudaSuccess ||
        cudaMalloc(&d_gate, bytes) != cudaSuccess ||
        cudaMalloc(&d_out, bytes) != cudaSuccess) {
        cleanup();
        return false;
    }
    if (cudaMemcpy(d_dry, dry_mono, bytes, cudaMemcpyHostToDevice) != cudaSuccess ||
        cudaMemcpy(d_tract, tract_reson, bytes, cudaMemcpyHostToDevice) != cudaSuccess ||
        cudaMemcpy(d_gate, voiced_gate, bytes, cudaMemcpyHostToDevice) != cudaSuccess) {
        cleanup();
        return false;
    }
    unsigned int threads = 256;
    unsigned int blocks = static_cast<unsigned int>(std::min<size_t>((num_frames + threads - 1) / threads, 1024));
    k_zoe_shimmer_fuse<<<blocks, threads>>>(d_dry, d_tract, d_gate, num_frames, sample_rate, d_out);
    bool ok = (cudaGetLastError() == cudaSuccess) &&
              (cudaMemcpy(out_fused, d_out, bytes, cudaMemcpyDeviceToHost) == cudaSuccess);
    cleanup();
    return ok;
}

}  // namespace lume::cuda_backend
