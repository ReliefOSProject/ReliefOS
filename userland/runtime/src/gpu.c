/* Legacy GPU ABI exports retain their null-argument error convention. */
#include <reliefos/gpu_sdk.h>
#include <errno.h>

int reliefos_gpu_diagnostics(struct reliefos_gpu_diagnostics *diagnostic)
{
    return diagnostic ? gpu_sdk_diagnostics(diagnostic) : -EINVAL;
}

int reliefos_gpu_info(struct reliefos_gpu_info *info)
{
    return info ? gpu_sdk_info(info) : -EINVAL;
}

int reliefos_gpu_create(struct reliefos_gpu_context *context)
{
    return context ? gpu_sdk_create(context) : -EINVAL;
}

int reliefos_gpu_render(const struct reliefos_gpu_frame *frame)
{
    return frame ? gpu_sdk_render(frame) : -EINVAL;
}

int reliefos_gpu_destroy(uint64_t handle)
{
    return gpu_sdk_destroy(handle);
}
