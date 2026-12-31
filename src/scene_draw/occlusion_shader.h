#pragma once

struct ID3D11Device;
struct ID3D11ComputeShader;

namespace crew::scenedraw::occlusion {
struct Constants {
    unsigned left,top,width,height;
    unsigned tile,wide,high,increasing;
};
bool CreateShader(ID3D11Device* device,ID3D11ComputeShader** shader) noexcept;
}
