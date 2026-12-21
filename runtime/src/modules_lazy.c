/*
 * modules_lazy.c - Module layout table for the Action Arcade Wrestling (AAWX, Unreal Engine 4, Win64, D3D11) Lazy JIT build.
 * Loads the game's PE modules from the user's own PC copy at runtime. All DLLs link at 0x180000000 and get relocated.
 * Optional DLLs missing from the game folder are skipped; only the executable is required.
 */
#ifdef W64_LAZY_JIT
#include "w64_gen.h"

static const uint32_t k_zero_disp = 0;

const w64_modspec_t w64_modspecs[] = {
    { "AAWX-Win64-Shipping", "AAWX/Binaries/Win64/AAWX-Win64-Shipping.exe", 0x140000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "PhysX3Common_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/PhysX3Common_x64.dll", 0x180000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "PxFoundation_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/PxFoundation_x64.dll", 0x182000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "PhysX3_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/PhysX3_x64.dll", 0x184000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "PhysX3Cooking_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/PhysX3Cooking_x64.dll", 0x186000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "PxPvdSDK_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/PxPvdSDK_x64.dll", 0x188000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "ApexFramework_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/ApexFramework_x64.dll", 0x18a000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "NvCloth_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/NvCloth_x64.dll", 0x18c000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "libogg_64", "Engine/Binaries/ThirdParty/Ogg/Win64/VS2015/libogg_64.dll", 0x18e000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "libvorbis_64", "Engine/Binaries/ThirdParty/Vorbis/Win64/VS2015/libvorbis_64.dll", 0x191000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "libvorbisfile_64", "Engine/Binaries/ThirdParty/Vorbis/Win64/VS2015/libvorbisfile_64.dll", 0x193000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "VICODynamics_Release", "Engine/Plugins/VICODynamicsPlugin/Source/VICODynamicsPlugin/VICODynamics/Lib/Win64/Release/VICODynamics_Release.dll", 0x195000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "tbb12", "AAWX/Binaries/Win64/tbb12.dll", 0x197000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "OpenImageDenoise", "AAWX/Binaries/Win64/OpenImageDenoise.dll", 0x199000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "APEX_Legacy_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/APEX_Legacy_x64.dll", 0x19e000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "APEX_Clothing_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/APEX_Clothing_x64.dll", 0x1a2000000ull, NULL, &k_zero_disp, NULL, 0 },
    { "APEX_Destructible_x64", "Engine/Binaries/ThirdParty/PhysX3/Win64/VS2015/APEX_Destructible_x64.dll", 0x1a6000000ull, NULL, &k_zero_disp, NULL, 0 },
};

const int w64_nmodspecs = (int)(sizeof(w64_modspecs) / sizeof(w64_modspecs[0]));
#endif /* W64_LAZY_JIT */
