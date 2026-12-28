#ifndef FGO_VK_REQUIRED_FEATURES_H
#define FGO_VK_REQUIRED_FEATURES_H
/* The device features the original's renderer cannot run without (vk_backend.cpp refuses a device that lacks one), as one list
   shared by the renderer and by the Android launcher's driver validation (src/platform/android/vk_probe.c), so a driver is
   judged by exactly what the game will ask of it. shaderInt64 is not in the list: without it the translator lowers the shaders'
   64-bit integers to 32-bit pairs (vk_spirv_int64.h). X(structure, member): `f2` is the VkPhysicalDeviceFeatures2 (features),
   `q11` / `q12` / `q13` the Vulkan 1.1 / 1.2 / 1.3 feature structures. */
#define FGO_VK_REQUIRED_FEATURES(X) \
    X(f2.features, textureCompressionBC) X(f2.features, geometryShader) X(f2.features, tessellationShader) \
    X(f2.features, samplerAnisotropy) X(f2.features, independentBlend) \
    X(f2.features, fragmentStoresAndAtomics) X(f2.features, vertexPipelineStoresAndAtomics) \
    X(f2.features, shaderStorageImageWriteWithoutFormat) X(f2.features, shaderClipDistance) \
    X(f2.features, imageCubeArray) X(f2.features, shaderImageGatherExtended) \
    X(q11, shaderDrawParameters) X(q12, bufferDeviceAddress) X(q12, timelineSemaphore) \
    X(q12, runtimeDescriptorArray) X(q12, descriptorBindingPartiallyBound) \
    X(q12, descriptorBindingSampledImageUpdateAfterBind) X(q12, shaderSampledImageArrayNonUniformIndexing) \
    X(q12, hostQueryReset) X(q12, uniformBufferStandardLayout) X(q13, dynamicRendering) X(q13, synchronization2)
#endif
