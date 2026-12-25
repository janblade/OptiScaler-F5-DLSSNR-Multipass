// The call sites of the bridges' bounded waits and parked release. bridge_wait_rule_smoke covers the rules, this one
// that the bridges use them: the bridges themselves cannot be built into a host test. Run from the repo root.
// cl /std:c++20 /EHsc /W4 /O2 tests\bridge_wait_sites_smoke.cpp
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

static int failures = 0;

static void Check(bool ok, const std::string& what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what.c_str());
        failures++;
    }
}

// The file's lines without their // comments
static std::vector<std::string> Lines(const std::string& path)
{
    std::ifstream file("OptiScaler/" + path);
    std::vector<std::string> lines;

    for (std::string line; std::getline(file, line);)
        lines.push_back(line.substr(0, line.find("//")));

    Check(!lines.empty(), "cannot read " + path);
    return lines;
}

static size_t Count(const std::vector<std::string>& lines, const char* text)
{
    size_t count = 0;

    for (const auto& line : lines)
        count += line.find(text) != std::string::npos;

    return count;
}

int main()
{
    for (const std::string name : { "IFeature_VkwDx12", "IFeature_Dx11wDx12" })
    {
        const auto source = Lines("upscalers/" + name + ".cpp");
        const auto header = Lines("upscalers/" + name + ".h");

        // The event is reused: only BridgeWait::Reach may wait on it
        for (const char* banned : { "INFINITE", "WaitForSingleObject", "SetEventOnCompletion" })
            Check(Count(source, banned) == 0, name + ".cpp waits by itself: " + banned);

        Check(Count(source, "BridgeWait::InitWork(") == 1, name + ".cpp: Init gives a stuck upscaler up");
        Check(Count(header, "BridgeWait::Inited(_workStuck,") == 1, name + ".h: IsInited says so");
        Check(Count(source, "parked.Park(") >= 2, name + ".cpp: an undrained release parks");
        Check(Count(source, "dx12Feature.release()") == Count(source, "DeleteOnOwnThread(dx12Feature.release()"),
              name + ".cpp: the upscaler is leaked");
    }

    Check(Count(Lines("upscalers/IFeature_VkwDx12.cpp"), "_workStuck = true;") == 1,
          "the stuck exit of the Vulkan bridge marks the upscaler");

    // The D3D11 swap chain's waits share one reused event too
    const auto swapChain = Lines("with_dx12/dx11_with_dx12_sc.cpp");

    for (const char* banned : { "INFINITE", "WaitForSingleObject", "SetEventOnCompletion" })
        Check(Count(swapChain, banned) == 0, std::string("dx11_with_dx12_sc.cpp waits by itself: ") + banned);

    // An unbounded wait for the device is skipped for a stuck upscaler
    for (const std::string path : { "upscalers/FeatureProvider_Vk.cpp", "inputs/NVNGX_DLSS_Vk.cpp" })
    {
        const auto lines = Lines(path);
        size_t waits = 0;

        for (size_t i = 0; i < lines.size(); i++)
        {
            if (lines[i].find("vkDeviceWaitIdle(") == std::string::npos)
                continue;

            waits++;
            Check(i > 0 && lines[i - 1].find("WorkStuck()") != std::string::npos,
                  path + ": vkDeviceWaitIdle without the stuck check");
        }

        Check(waits > 0, path + ": no vkDeviceWaitIdle found, update this test");
    }

    const auto retire = Lines("misc/DeferredRelease.cpp");

    for (const char* call : { "ParkedObjects().Poll(", "ParkedObjects().ReleaseOwner(",
                              "ParkedObjects().DropOwnersExcept(" })
        Check(Count(retire, call) == 1, std::string("DeferredRelease.cpp does not call ") + call);

    if (failures == 0)
        std::printf("bridge_wait_sites_smoke: PASS\n");

    return failures == 0 ? 0 : 1;
}
