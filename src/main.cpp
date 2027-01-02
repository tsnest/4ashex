#include <filesystem>
namespace fs = std::filesystem;

#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <unordered_map>

#include <lz4.h>
#include "quicklz.h"
#include "names.h"

#include "d3dx11effect.h"
#include "d3dcompiler.h"

#pragma comment(lib, "D3D11.lib")


#define scast static_cast
#define rcast reinterpret_cast

static uint32_t ReadU32(std::ifstream& file) {
    uint32_t result;
    file.read(rcast<char*>(&result), sizeof(uint32_t));
    return result;
}

template <typename T>
void ReadStruct(std::ifstream& file, T& s) {
    file.read(rcast<char*>(&s), sizeof(s));
}


struct Chunk {
    uint32_t id;
    uint32_t size;
};

bool DumpEffect(ID3DX11Effect* effect, const fs::path& outPath);

// Picks the codec by the header inside the blob:
//   newer game (dx11): u32 compressed size, u32 decompressed size, LZ4 data
//   older game (dx10): QuickLZ block with its own 9-byte header
static int DecompressBlob(const std::vector<char>& src, std::vector<char>& dst) {
    const uint8_t* in = rcast<const uint8_t*>(src.data());

    if (IsQuickLZ(in, src.size(), dst.size())) {
        return QuickLZDecompress(in, src.size(), rcast<uint8_t*>(dst.data()), dst.size());
    }

    if (src.size() < 8) {
        return -1;
    }
    return LZ4_decompress_safe(src.data() + 8, dst.data(), scast<int>(src.size() - 8), scast<int>(dst.size()));
}

template <typename T>
static std::string PrintHex(const T& value) {
    std::ostringstream ss;
    const size_t numNibbles = sizeof(value) * 2;
    ss << "0x" << std::setfill('0') << std::setw(numNibbles) << std::right << std::hex << value;
    return std::move(ss.str());
}

int wmain(int argc, wchar_t* argv[], wchar_t* envp[]) {
    if (argc < 2) {
        std::cout << "Usage: 4ashex path_to_shaders_archive [output_folder] [names_file]" << std::endl << std::endl;
        return -1;
    }

    fs::path executablePath = argv[0];
    fs::path inputFilePath = argv[1];
    fs::path outFolder = (argc >= 3) ? argv[2] : executablePath.parent_path();

    // names.txt next to the executable, unless another file is given
    const fs::path namesPath = (argc >= 4) ? fs::path(argv[3]) : executablePath.parent_path() / "names.txt";
    const NameTable names = LoadNames(namesPath);
    std::cout << "Loaded " << names.size() << " names from " << namesPath << std::endl << std::endl;
    size_t numBlobs = 0, numNamed = 0;

    std::ifstream file(inputFilePath, std::ifstream::binary);
    if (file.good()) {
        ID3D11Device* device = nullptr;
        HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr);
        if (FAILED(hr)) {
            std::cerr << "Failed to create Direct3D 11 Device!" << std::endl;
            return -1;
        }

        Chunk chunk;
        // stops cleanly at the end of the file
        while (file.read(rcast<char*>(&chunk), sizeof(chunk))) {
            const uint32_t crc = ReadU32(file);
            const uint32_t sizeUncompressed = ReadU32(file);

            if (!file || chunk.size < sizeof(uint32_t[2])) {
                std::cerr << "Damaged or truncated archive!" << std::endl;
                break;
            }

            const uint32_t sizeCompressed = chunk.size - sizeof(uint32_t[2]);

            std::string shaderName = PrintHex(crc);
            std::string fxFileName = std::string("shader_") + shaderName + ".hlsl";
            ++numBlobs;
            const auto found = names.find(crc);
            if (found != names.end()) {
                shaderName += " " + found->second;
                fxFileName = SafeFileName(found->second) + ".hlsl";
                ++numNamed;
            }

            std::cout << "Shader blob [" << shaderName << "], compressed = " << sizeCompressed << ", uncompressed = " << sizeUncompressed << std::endl;

            std::vector<char> bufferCompressed(sizeCompressed);
            std::vector<char> bufferUncompressed(sizeUncompressed);

            if (!file.read(bufferCompressed.data(), sizeCompressed)) {
                std::cerr << "Damaged or truncated archive!" << std::endl;
                break;
            }

            const int result = DecompressBlob(bufferCompressed, bufferUncompressed);
            if (result > 0 && scast<uint32_t>(result) == sizeUncompressed) {
                //std::string fileName = std::string("shader_") + shaderName + ".bin";
                //fs::path binPath = outFolder / fileName;

                //std::cout << "  Writing blob to " << binPath << " ..." << std::endl;

                //std::ofstream outFile(binPath, std::ofstream::binary);
                //if (outFile.good()) {
                //    outFile.write(bufferUncompressed.data(), bufferUncompressed.size());
                //    outFile.flush();
                //    outFile.close();

                //    std::cout << "  Done!" << std::endl;
                //} else {
                //    std::cerr << "  Failed to write out uncompressed shader blob!" << std::endl;
                //}

                std::cout << "  Disassembling shader blob ..." << std::endl;

                ID3DX11Effect* effect = nullptr;
                hr = D3DX11CreateEffectFromMemory(bufferUncompressed.data(), bufferUncompressed.size(), 0, device, &effect);
                if (SUCCEEDED(hr)) {
                    fs::path fxPath = outFolder / fxFileName;

                    std::cout << "  Writing disassembly to " << fxFileName << " ..." << std::endl;
                    if (DumpEffect(effect, fxPath)) {
                        std::cout << "  Done!" << std::endl;
                    } else {
                        std::cerr << "  Failed to write out disassembled shader blob!" << std::endl;
                    }
                    effect->Release();
                } else {
                    std::cerr << "  Failed to disassemble shader blob! Error code " << PrintHex(hr) << std::endl;
                }
            } else {
                std::cerr << "Failed to decompress!" << std::endl;
            }

            std::cout << std::endl;
        }

        std::cout << "Names found for " << numNamed << " of " << numBlobs << " blobs" << std::endl;

        file.close();

        device->Release();
    }

    return 0;
}

void DumpVariable(std::ostringstream& ss, ID3DX11EffectVariable* var, const std::string& whitespaces) {
    D3DX11_EFFECT_VARIABLE_DESC varDesc;
    var->GetDesc(&varDesc);

    ID3DX11EffectType* type = var->GetType();
    D3DX11_EFFECT_TYPE_DESC typeDesc;
    type->GetDesc(&typeDesc);

    ss << whitespaces << typeDesc.TypeName << " " << varDesc.Name << ";" << std::endl;
}

void DumpConstantBuffer(std::ostringstream& ss, ID3DX11EffectConstantBuffer* cb) {
    D3DX11_EFFECT_VARIABLE_DESC cbDesc;
    cb->GetDesc(&cbDesc);

    const bool explicitBindPoint = cbDesc.Flags & D3DX11_EFFECT_VARIABLE_EXPLICIT_BIND_POINT;
    const size_t bindPoint = explicitBindPoint ? cbDesc.ExplicitBindPoint : 0;
    std::string bindPointStr = explicitBindPoint ? (std::string(" : register(b") + std::to_string(cbDesc.ExplicitBindPoint) + ")") : "";

    ss << "cbufer "
       << cbDesc.Name
       << bindPointStr
       << " {"
       << std::endl;

    ID3DX11EffectType* type = cb->GetType();
    D3DX11_EFFECT_TYPE_DESC typeDesc;
    type->GetDesc(&typeDesc);

    for (UINT i = 0; i < typeDesc.Members; ++i) {
        DumpVariable(ss, cb->GetMemberByIndex(i), "    ");
    }

    ss << "};" << std::endl;
}

std::string DisasmShader(const void* bytecode, const UINT bytecodeLen) {
    std::string disasm;

    if (bytecode && bytecodeLen) {
        ID3D10Blob* blob = nullptr;
        UINT flags = D3D_DISASM_ENABLE_DEFAULT_VALUE_PRINTS | D3D_DISASM_ENABLE_INSTRUCTION_NUMBERING;
        HRESULT hr = D3DDisassemble(bytecode, bytecodeLen, flags, nullptr, &blob);
        if (SUCCEEDED(hr)) {
            disasm = (const char*)blob->GetBufferPointer();
            blob->Release();
        }
    }

    return std::move(disasm);
}

void DumpPass(std::ostringstream& ss, ID3DX11EffectPass* pass, const std::string& whitespaces) {
    D3DX11_PASS_DESC passDesc;
    pass->GetDesc(&passDesc);

    ss << whitespaces << "pass " << passDesc.Name << " {" << std::endl;

    //VS
    D3DX11_PASS_SHADER_DESC vsDesc;
    pass->GetVertexShaderDesc(&vsDesc);
    if (vsDesc.pShaderVariable && vsDesc.pShaderVariable->IsValid()) {
        D3DX11_EFFECT_SHADER_DESC shDesc;
        vsDesc.pShaderVariable->GetShaderDesc(0, &shDesc);
        std::string disasm = DisasmShader(shDesc.pBytecode, shDesc.BytecodeLength);

        ss << whitespaces << "    " << "//Vertex shader:" << std::endl;

        D3DX11_EFFECT_VARIABLE_DESC varDesc;
        vsDesc.pShaderVariable->GetDesc(&varDesc);

        ss << whitespaces << "    " << "vertexshader " << varDesc.Name << " {" << std::endl;
        ss << whitespaces << "        " << disasm << std::endl;
        ss << whitespaces << "    }" << std::endl;
    }

    //PS
    D3DX11_PASS_SHADER_DESC psDesc;
    pass->GetPixelShaderDesc(&psDesc);
    if (psDesc.pShaderVariable && psDesc.pShaderVariable->IsValid()) {
        D3DX11_EFFECT_SHADER_DESC shDesc;
        psDesc.pShaderVariable->GetShaderDesc(0, &shDesc);
        std::string disasm = DisasmShader(shDesc.pBytecode, shDesc.BytecodeLength);

        ss << whitespaces << "    " << "//Pixel shader:" << std::endl;

        D3DX11_EFFECT_VARIABLE_DESC varDesc;
        psDesc.pShaderVariable->GetDesc(&varDesc);

        ss << whitespaces << "    " << "pixelshader " << varDesc.Name << " {" << std::endl;
        ss << whitespaces << "        " << disasm << std::endl;
        ss << whitespaces << "    }" << std::endl;
    }

    ss << whitespaces << "}" << std::endl;
}

void DumpTechnique(std::ostringstream& ss, ID3DX11EffectTechnique* technique) {
    D3DX11_TECHNIQUE_DESC techDesc;
    technique->GetDesc(&techDesc);

    ss << "technique " << techDesc.Name << " {" << std::endl;
    for (UINT i = 0; i < techDesc.Passes; ++i) {
        DumpPass(ss, technique->GetPassByIndex(i), "    ");
    }
    ss << "}" << std::endl;
}

bool DumpEffect(ID3DX11Effect* effect, const fs::path& outPath) {
    bool result = false;

    std::ostringstream ss;

    D3DX11_EFFECT_DESC fxDesc;
    effect->GetDesc(&fxDesc);

    //ss << "// Global Variables, " << fxDesc.GlobalVariables << std::endl;
    //for (UINT i = 0; i < fxDesc.GlobalVariables; ++i) {
    //    DumpVariable(ss, effect->GetVariableByIndex(i), "");
    //}
    //ss << "// =====================" << std::endl;

    //ss << std::endl;

    //ss << "// Constant Buffers, " << fxDesc.ConstantBuffers << std::endl;
    //for (UINT i = 0; i < fxDesc.ConstantBuffers; ++i) {
    //    DumpConstantBuffer(ss, effect->GetConstantBufferByIndex(i));
    //    ss << std::endl;
    //}
    //ss << "// =====================" << std::endl;

    //ss << std::endl;

    ss << "// Techniques, " << fxDesc.Techniques << std::endl;
    for (UINT i = 0; i < fxDesc.Techniques; ++i) {
        DumpTechnique(ss, effect->GetTechniqueByIndex(i));
        ss << std::endl;
    }
    ss << "// =====================" << std::endl;

    ss << std::endl;

    std::string str = ss.str();

    std::ofstream outFile(outPath, std::ofstream::binary);
    if (outFile.good()) {
        outFile.write(str.c_str(), str.length());
        outFile.flush();
        outFile.close();

        result = true;
    }

    return result;
}
