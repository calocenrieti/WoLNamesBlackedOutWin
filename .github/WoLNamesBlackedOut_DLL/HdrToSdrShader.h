#pragma once

#include "CoreTypes.h"
#include <d3d11.h>
#include <wrl/client.h>

namespace WoLNamesBlackedOut::Core {

class HdrToSdrShader {
public:
	HdrToSdrShader() = default;
	~HdrToSdrShader();

	HdrToSdrShader(const HdrToSdrShader&) = delete;
	HdrToSdrShader& operator=(const HdrToSdrShader&) = delete;

	bool Initialize(ID3D11Device* device);
	bool Process(
		ID3D11DeviceContext* context,
		ID3D11Texture2D* source,
		HdrTransferMode transferMode,
		bool sourceIsBt2020,
		Microsoft::WRL::ComPtr<ID3D11Texture2D>& output);
	void Release();

private:
	Microsoft::WRL::ComPtr<ID3D11Device> device_;
	Microsoft::WRL::ComPtr<ID3D11VertexShader> vertexShader_;
	Microsoft::WRL::ComPtr<ID3D11PixelShader> pixelShader_;
	Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizerState_;
	Microsoft::WRL::ComPtr<ID3D11Buffer> constantBuffer_;
	bool initialized_ = false;
};

} // namespace WoLNamesBlackedOut::Core
