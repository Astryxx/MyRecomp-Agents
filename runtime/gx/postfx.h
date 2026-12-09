#pragma once
#include <d3d11.h>

// Render thread, before the picture is shown or saved: runs the post-processing the settings
// ask for (g_config.fxaa, g_config.sharpen) on the texture region (u0, v0)-(u1, v1). Returns
// the texture to show and updates the region; with nothing to do, the input unchanged.
ID3D11ShaderResourceView* PostFx_Apply(ID3D11ShaderResourceView* srv, float& u0, float& v0, float& u1, float& v1);
