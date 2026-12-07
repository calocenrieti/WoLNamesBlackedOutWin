#include "pch.h"
#include "HdrToSdrShader.h"
#include <d3dcompiler.h>
#include <cstring>

#pragma comment(lib, "d3dcompiler.lib")

namespace WoLNamesBlackedOut::Core {

namespace {

const char* hdr_to_sdr_shader_source = R"(
cbuffer HdrParams : register(b0) {
	uint transferMode;
	uint sourceIsBt2020;
	uint2 padding;
};

Texture2D<float4> sourceImage : register(t0);

struct VertexOutput {
	float4 position : SV_Position;
};

VertexOutput VSMain(uint vertexId : SV_VertexID) {
	VertexOutput output;
	float2 position = float2((vertexId << 1) & 2, vertexId & 2);
	output.position = float4(position * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
	return output;
}

float3 PqToLinear(float3 encoded) {
	const float m1 = 2610.0 / 16384.0;
	const float m2 = 2523.0 / 32.0;
	const float c1 = 3424.0 / 4096.0;
	const float c2 = 2413.0 / 128.0;
	const float c3 = 2392.0 / 128.0;
	float3 p = pow(saturate(encoded), 1.0 / m2);
	float3 numerator = max(p - c1, 0.0);
	float3 denominator = max(c2 - c3 * p, 1.0e-6);
	return pow(numerator / denominator, 1.0 / m1) * 100.0;
}

float3 HlgToLinear(float3 encoded) {
	const float a = 0.17883277;
	const float b = 0.28466892;
	const float c = 0.55991073;
	float3 low = (encoded * encoded) / 3.0;
	float3 high = (exp((encoded - c) / a) + b) / 12.0;
	float3 sceneLinear = lerp(low, high, step(0.5, encoded));
	float sceneLuma = max(dot(sceneLinear, float3(0.2627, 0.6780, 0.0593)), 1.0e-6);
	return sceneLinear * pow(sceneLuma, 0.2) * 10.0;
}

float3 Bt709EncodedRgbToBt2020(float3 rgb709) {
	float y = dot(rgb709, float3(0.2126, 0.7152, 0.0722));
	float cb = (rgb709.b - y) / 1.8556;
	float cr = (rgb709.r - y) / 1.5748;
	return float3(
		y + 1.4746 * cr,
		y - 0.16455 * cb - 0.57135 * cr,
		y + 1.8814 * cb);
}

float3 Bt2020ToBt709(float3 color) {
	return float3(
		1.660491 * color.r - 0.587641 * color.g - 0.072850 * color.b,
	   -0.124550 * color.r + 1.132900 * color.g - 0.008349 * color.b,
	   -0.018151 * color.r - 0.100579 * color.g + 1.118730 * color.b);
}

float AcesToneMap(float value) {
	return saturate((value * (2.51 * value + 0.03)) / (value * (2.43 * value + 0.59) + 0.14));
}

float3 Bt709Oetf(float3 linearColor) {
	float3 low = linearColor * 4.5;
	float3 high = 1.099 * pow(max(linearColor, 0.0), 0.45) - 0.099;
	return lerp(low, high, step(0.018, linearColor));
}

float4 PSMain(VertexOutput input) : SV_Target {
	int2 pixel = int2(input.position.xy);
	float3 encoded = saturate(sourceImage.Load(int3(pixel, 0)).rgb);
	if (sourceIsBt2020 != 0) {
		encoded = saturate(Bt709EncodedRgbToBt2020(encoded));
	}
	float3 linearColor = (transferMode == 1) ? PqToLinear(encoded) : HlgToLinear(encoded);
	if (sourceIsBt2020 != 0) {
		linearColor = Bt2020ToBt709(linearColor);
	}
	linearColor = max(linearColor, 0.0);
	float luminance = dot(linearColor, float3(0.2126, 0.7152, 0.0722));
	float mappedLuminance = AcesToneMap(luminance);
	float3 mappedColor = linearColor * (mappedLuminance / max(luminance, 1.0e-6));
	return float4(saturate(Bt709Oetf(mappedColor)), 1.0);
}
)";

struct HdrParams {
	UINT transferMode;
	UINT sourceIsBt2020;
	UINT padding[2];
};

bool CompileShader(const char* entryPoint, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& bytecode) {
	Microsoft::WRL::ComPtr<ID3DBlob> errors;
	HRESULT hr = D3DCompile(
		hdr_to_sdr_shader_source,
		std::strlen(hdr_to_sdr_shader_source),
		"HdrToSdrShader",
		nullptr,
		nullptr,
		entryPoint,
		target,
		D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3,
		0,
		&bytecode,
		&errors);
	if (FAILED(hr)) {
		if (errors) {
			OutputDebugStringA("[HdrToSdrShader] Shader compile failed: ");
			OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
			OutputDebugStringA("\n");
		}
		return false;
	}
	return true;
}

} // namespace

HdrToSdrShader::~HdrToSdrShader() {
	Release();
}

bool HdrToSdrShader::Initialize(ID3D11Device* device) {
	if (!device) {
		return false;
	}
	if (initialized_) {
		return true;
	}

	Microsoft::WRL::ComPtr<ID3DBlob> vertexBytecode;
	Microsoft::WRL::ComPtr<ID3DBlob> pixelBytecode;
	if (!CompileShader("VSMain", "vs_5_0", vertexBytecode) ||
		!CompileShader("PSMain", "ps_5_0", pixelBytecode)) {
		return false;
	}

	HRESULT hr = device->CreateVertexShader(
		vertexBytecode->GetBufferPointer(), vertexBytecode->GetBufferSize(), nullptr, &vertexShader_);
	if (FAILED(hr)) {
		OutputDebugStringA("[HdrToSdrShader] CreateVertexShader failed\n");
		Release();
		return false;
	}

	hr = device->CreatePixelShader(
		pixelBytecode->GetBufferPointer(), pixelBytecode->GetBufferSize(), nullptr, &pixelShader_);
	if (FAILED(hr)) {
		OutputDebugStringA("[HdrToSdrShader] CreatePixelShader failed\n");
		Release();
		return false;
	}

	D3D11_RASTERIZER_DESC rasterizerDesc = {};
	rasterizerDesc.FillMode = D3D11_FILL_SOLID;
	rasterizerDesc.CullMode = D3D11_CULL_NONE;
	rasterizerDesc.DepthClipEnable = TRUE;
	hr = device->CreateRasterizerState(&rasterizerDesc, &rasterizerState_);
	if (FAILED(hr)) {
		OutputDebugStringA("[HdrToSdrShader] CreateRasterizerState failed\n");
		Release();
		return false;
	}

	D3D11_BUFFER_DESC bufferDesc = {};
	bufferDesc.ByteWidth = sizeof(HdrParams);
	bufferDesc.Usage = D3D11_USAGE_DYNAMIC;
	bufferDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	bufferDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
	hr = device->CreateBuffer(&bufferDesc, nullptr, &constantBuffer_);
	if (FAILED(hr)) {
		OutputDebugStringA("[HdrToSdrShader] CreateBuffer failed\n");
		Release();
		return false;
	}

	device_ = device;
	initialized_ = true;
	OutputDebugStringA("[HdrToSdrShader] Initialized\n");
	return true;
}

bool HdrToSdrShader::Process(
	ID3D11DeviceContext* context,
	ID3D11Texture2D* source,
	HdrTransferMode transferMode,
	bool sourceIsBt2020,
	Microsoft::WRL::ComPtr<ID3D11Texture2D>& output) {
	if (!initialized_ || !context || !source || transferMode == HdrTransferMode::None) {
		return false;
	}

	D3D11_TEXTURE2D_DESC sourceDesc = {};
	source->GetDesc(&sourceDesc);
	if (sourceDesc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || sourceDesc.SampleDesc.Count != 1) {
		OutputDebugStringA("[HdrToSdrShader] Input must be a non-MSAA BGRA8 texture\n");
		return false;
	}

	D3D11_TEXTURE2D_DESC outputDesc = sourceDesc;
	outputDesc.Usage = D3D11_USAGE_DEFAULT;
	outputDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
	outputDesc.CPUAccessFlags = 0;
	outputDesc.MiscFlags = 0;
	outputDesc.ArraySize = 1;
	outputDesc.MipLevels = 1;
	if (FAILED(device_->CreateTexture2D(&outputDesc, nullptr, &output)) || !output) {
		OutputDebugStringA("[HdrToSdrShader] CreateTexture2D failed\n");
		return false;
	}

	Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> sourceView;
	HRESULT hr = device_->CreateShaderResourceView(source, nullptr, &sourceView);
	if (FAILED(hr) || !sourceView) {
		OutputDebugStringA("[HdrToSdrShader] CreateShaderResourceView failed\n");
		output.Reset();
		return false;
	}

	Microsoft::WRL::ComPtr<ID3D11RenderTargetView> outputView;
	hr = device_->CreateRenderTargetView(output.Get(), nullptr, &outputView);
	if (FAILED(hr) || !outputView) {
		OutputDebugStringA("[HdrToSdrShader] CreateRenderTargetView failed\n");
		output.Reset();
		return false;
	}

	D3D11_MAPPED_SUBRESOURCE mapped = {};
	hr = context->Map(constantBuffer_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
	if (FAILED(hr) || !mapped.pData) {
		OutputDebugStringA("[HdrToSdrShader] Map constant buffer failed\n");
		output.Reset();
		return false;
	}
	HdrParams params = {};
	params.transferMode = static_cast<UINT>(transferMode);
	params.sourceIsBt2020 = sourceIsBt2020 ? 1u : 0u;
	std::memcpy(mapped.pData, &params, sizeof(params));
	context->Unmap(constantBuffer_.Get(), 0);

	D3D11_VIEWPORT viewport = {};
	viewport.Width = static_cast<float>(sourceDesc.Width);
	viewport.Height = static_cast<float>(sourceDesc.Height);
	viewport.MinDepth = 0.0f;
	viewport.MaxDepth = 1.0f;

	ID3D11RenderTargetView* renderTarget = outputView.Get();
	ID3D11ShaderResourceView* shaderResource = sourceView.Get();
	ID3D11Buffer* constantBuffer = constantBuffer_.Get();
	context->OMSetRenderTargets(1, &renderTarget, nullptr);
	context->RSSetViewports(1, &viewport);
	context->RSSetState(rasterizerState_.Get());
	context->OMSetBlendState(nullptr, nullptr, 0xffffffff);
	context->OMSetDepthStencilState(nullptr, 0);
	context->IASetInputLayout(nullptr);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context->VSSetShader(vertexShader_.Get(), nullptr, 0);
	context->PSSetShader(pixelShader_.Get(), nullptr, 0);
	context->PSSetShaderResources(0, 1, &shaderResource);
	context->PSSetConstantBuffers(0, 1, &constantBuffer);
	context->Draw(3, 0);

	ID3D11ShaderResourceView* nullResource = nullptr;
	ID3D11RenderTargetView* nullTarget = nullptr;
	context->PSSetShaderResources(0, 1, &nullResource);
	context->OMSetRenderTargets(1, &nullTarget, nullptr);
	return true;
}

void HdrToSdrShader::Release() {
	initialized_ = false;
	constantBuffer_.Reset();
	rasterizerState_.Reset();
	pixelShader_.Reset();
	vertexShader_.Reset();
	device_.Reset();
}

} // namespace WoLNamesBlackedOut::Core
