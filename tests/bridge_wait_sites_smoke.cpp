// The call sites of the bridges' bounded waits and parked release. bridge_wait_rule_smoke covers the rules, this one
// that the bridges use them: the bridges themselves cannot be built into a host test. Run from the repo root.
// cl /std:c++20 /EHsc /W4 /O2 tests\bridge_wait_sites_smoke.cpp
#include <cstdio>
#include <fstream>
#include <initializer_list>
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

// The lines of the function whose definition line contains signature, up to the next line starting with '}'
static std::vector<std::string> Body(const std::vector<std::string>& lines, const std::string& signature)
{
    std::vector<std::string> body;
    size_t i = 0;

    while (i < lines.size() && lines[i].find(signature) == std::string::npos)
        i++;

    for (; i < lines.size() && (body.empty() || lines[i].rfind("}", 0) != 0); i++)
        body.push_back(lines[i]);

    Check(!body.empty(), "cannot find " + signature);
    return body;
}

// The index of the first line holding text, lines.size() when none does
static size_t Find(const std::vector<std::string>& lines, const char* text)
{
    for (size_t i = 0; i < lines.size(); i++)
        if (lines[i].find(text) != std::string::npos)
            return i;

    return lines.size();
}

// Every text is there, each on a later line than the one before
static bool InOrder(const std::vector<std::string>& lines, std::initializer_list<const char*> texts)
{
    size_t previous = 0;
    bool first = true;

    for (const char* text : texts)
    {
        const auto at = Find(lines, text);

        if (at == lines.size() || (!first && at <= previous))
            return false;

        previous = at;
        first = false;
    }

    return true;
}

// The '{ }' block around the first line holding text takes a lock, and after is only reached once that block closed
static bool LockedBlockEndsBefore(const std::vector<std::string>& lines, const char* text, const char* after)
{
    const auto at = Find(lines, text);

    if (at == lines.size())
        return false;

    bool locked = false;
    int depth = 0;

    for (size_t i = at; i-- > 0 && depth <= 0;)
    {
        for (const char c : lines[i])
            depth += c == '{' ? 1 : c == '}' ? -1 : 0;

        if (depth <= 0)
            locked = locked || lines[i].find("lock_guard") != std::string::npos ||
                     lines[i].find("unique_lock") != std::string::npos ||
                     lines[i].find("scoped_lock") != std::string::npos;
    }

    depth = 0;
    size_t i = at + 1;

    for (; i < lines.size() && depth >= 0; i++)
        for (const char c : lines[i])
            depth += c == '{' ? 1 : c == '}' ? -1 : 0;

    return locked && depth < 0 && Find(lines, after) >= i && Find(lines, after) < lines.size();
}

int main()
{
    struct Bridge
    {
        std::string name;
        size_t parks; // the release of a bridge whose last upscale did not finish
    };

    // The D3D11 bridge's release parks in upscalers/BridgeRelease.h, checked below
    for (const auto& [name, parks] : { Bridge { "IFeature_VkwDx12", 3 }, Bridge { "IFeature_Dx11wDx12", 0 } })
    {
        const auto source = Lines("upscalers/" + name + ".cpp");
        const auto header = Lines("upscalers/" + name + ".h");

        // The event is reused: only BridgeWait::Reach may wait on it
        for (const char* banned : { "INFINITE", "WaitForSingleObject", "SetEventOnCompletion" })
            Check(Count(source, banned) == 0, name + ".cpp waits by itself: " + banned);

        Check(Count(source, "BridgeWait::InitWork(") == 1, name + ".cpp: Init gives a stuck upscaler up");
        Check(Count(header, "BridgeWait::Inited(_workStuck,") == 1, name + ".h: IsInited says so");
        Check(Count(source, "parked.Park(") == parks, name + ".cpp: an undrained release parks, update this test");
        Check(Count(source, "if (_workStuck)") == 1, name + ".cpp: Init of a given up upscaler returns at once");
        Check(Count(source, "dx12Feature.release()") == Count(source, "DeleteOnOwnThread(dx12Feature.release()") &&
                  Count(source, "dx12Feature.release()") > 0,
              name + ".cpp: the upscaler is leaked");
    }

    // The stuck exits mark the upscaler and have it replaced
    const auto vulkan = Lines("upscalers/IFeature_VkwDx12.cpp");
    const auto evaluateVk = Body(vulkan, "bool IFeature_VkwDx12::ProcessVulkanTextures(");
    Check(Count(vulkan, "_workStuck = true;") == 1 && Count(evaluateVk, "_workStuck = true;") == 1,
          "the stuck exit of the Vulkan bridge marks the upscaler");
    Check(Count(evaluateVk, "changeBackend[Handle()->Id] = true;") >= 1, "the Vulkan bridge's stuck exit replaces it");

    // The parked release hands the bridge's device over to the upscaler's deletion, it is not released twice
    Check(Count(Body(vulkan, "void IFeature_VkwDx12::ReleaseSharedResources()"),
                "std::exchange(_bridgeDevice, nullptr)") == 1,
          "the Vulkan bridge's parked release takes its device");

    const auto d3d11 = Lines("upscalers/IFeature_Dx11wDx12.cpp");
    const auto textures = Body(d3d11, "bool IFeature_Dx11wDx12::ProcessDx11Textures(");
    const auto evaluate = Body(d3d11, "bool IFeature_Dx11wDx12::Evaluate(");
    Check(Count(d3d11, "_workStuck = true;") == 2 && Count(textures, "_workStuck = true;") == 1,
          "the D3D11 bridge's failed allocator wait marks the upscaler");
    // Otherwise every Evaluate repeats the release and the failing recreate, and the upscaler is never replaced
    const std::vector<std::string> recreate(evaluate.begin() + Find(evaluate, "if (!CreateD3D12Objects())"),
                                            evaluate.begin() + Find(evaluate, "Dx11DeviceContext = dc"));
    Check(Count(recreate, "_workStuck = true;") == 1 &&
              InOrder(recreate, { "if (!CreateD3D12Objects())", "_workStuck = true;", "return false;" }),
          "the D3D11 bridge's failed recreate gives the bridge up");
    // The D3D11 caller picks the fallback (NVNGX_DLSS_Dx11.cpp), the bridge only gives up
    Check(Count(textures, "newBackend = Upscaler::FSR22") == 0,
          "the D3D11 bridge's failed allocator wait chooses a fallback, the D3D11 caller owns that");

    // The release runs the tested helper; a context change keeps the fence and its values
    const auto release = Body(d3d11, "void IFeature_Dx11wDx12::ReleaseSharedResources(");
    Check(Count(release, "BridgeWait::ReleaseShared(") == 1 && Count(release, "std::exchange(Dx12Fence") == 0,
          "the D3D11 bridge's release runs BridgeWait::ReleaseShared");

    const auto releaseHelper = Lines("upscalers/BridgeRelease.h");
    Check(Count(releaseHelper, "parked.Park(") == 2, "BridgeRelease.h: an undrained release parks, update this test");

    // A context change that could not be completed never counts as taken
    Check(InOrder(evaluate, { "CreateD3D12Objects()", "Dx11DeviceContext = dc" }),
          "the D3D11 bridge takes the new context only once its D3D12 objects are made");

    // The D3D11 caller replaces every bridge upscaler that stops being inited
    const auto dx11Input = Lines("inputs/NVNGX_DLSS_Dx11.cpp");
    for (const char* upscaler : { "Upscaler::XeSS_on12", "Upscaler::FFX_on12", "Upscaler::FSR21_on12",
                                  "Upscaler::FSR22_on12", "Upscaler::DLSS_on12" })
        Check(Count(Body(dx11Input, "NVSDK_NGX_D3D11_EvaluateFeature("), upscaler) == 1,
              std::string("NVNGX_DLSS_Dx11.cpp does not fall back from ") + upscaler);

    // A given up bridge's fallback is written to the config, so the bridge is not created again
    Check(Count(Lines("upscalers/FeatureProvider_Dx11.cpp"), "cfg.Dx11Upscaler = upscaler;") == 1 &&
              Count(Lines("upscalers/FeatureProvider_Vk.cpp"), "cfg.VulkanUpscaler = upscaler;") == 1,
          "a fallback is written to the config, so a given up bridge is not created again");

    // A device created with a destroyed one's handle: its stale entries are dropped, then parking for it works again
    const auto hooks = Lines("hooks/Vulkan_Hooks.cpp");
    Check(InOrder(Body(hooks, "static VkResult hkvkCreateDevice("),
                  { "DeferredRelease::DropOwnersExcept(_hookedDevices)", "DeferredRelease::ReviveOwner(",
                    "_hookedDevices.insert(" }),
          "Vulkan_Hooks.cpp: drop the stale entries, revive the handle, then insert the new device");
    Check(LockedBlockEndsBefore(Body(hooks, "static void hkvkDestroyDevice("), "_hookedDevices.erase(",
                                "DeferredRelease::ReleaseOwner("),
          "Vulkan_Hooks.cpp: the destroyed device leaves the live list before its closures run, outside the lock");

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
            Check(i > 0 && (lines[i - 1].find("&& !deviceContext->WorkStuck())") != std::string::npos ||
                            lines[i - 1].find("if (!dc->WorkStuck())") != std::string::npos),
                  path + ": vkDeviceWaitIdle without the stuck check");
        }

        Check(waits > 0, path + ": no vkDeviceWaitIdle found, update this test");
    }

    const auto retire = Lines("misc/DeferredRelease.cpp");

    for (const char* call : { "ParkedObjects().Poll(", "ParkedObjects().ReleaseOwner(",
                              "ParkedObjects().DropOwnersExcept(", "ParkedObjects().Revive(" })
        Check(Count(retire, call) == 1, std::string("DeferredRelease.cpp does not call ") + call);

    if (failures == 0)
        std::printf("bridge_wait_sites_smoke: PASS\n");

    return failures == 0 ? 0 : 1;
}
