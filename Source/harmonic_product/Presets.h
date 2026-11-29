#pragma once

#include <JuceHeader.h>

namespace harmonicui
{
// Round151 用户预设（移植自 limiter_product/Presets.h，Round146 模式）。
// 文件级 XML 预设：包装器 HarmonicControlPreset（name/formatVersion），
// 子节点 = APVTS 完整状态 HarmonicControlStateV1（与宿主存档同构，
// 载入走 parameters.replaceState 同一通道）。全部函数仅限消息线程。
class PresetManager
{
public:
    static constexpr int kFormatVersion = 1;

    static juce::File defaultDirectory()
    {
        return juce::File::getSpecialLocation(
                   juce::File::userApplicationDataDirectory)
            .getChildFile("Miawy Research")
            .getChildFile("Harmonic Control")
            .getChildFile("Presets");
    }

    static juce::Array<juce::File> scan(const juce::File& directory)
    {
        juce::Array<juce::File> files;
        if (directory.isDirectory())
            directory.findChildFiles(files, juce::File::findFiles, false,
                                     "*.xml");
        files.sort();
        return files;
    }

    // 文件名消毒：去除路径分隔与 Windows 非法字符，去空格首尾，
    // 空则回退 "Preset"，上限 64 字符。
    static juce::String sanitizeName(juce::String name)
    {
        name = name.trim();
        name = name.replaceCharacters("\\/:*?\"<>|", "__________");
        while (name.contains("  "))
            name = name.replace("  ", " ");
        name = name.trim();
        if (name.isEmpty())
            name = "Preset";
        if (name.length() > 64)
            name = name.substring(0, 64).trim();
        return name;
    }

    static juce::File fileForName(const juce::File& directory,
                                  const juce::String& name)
    {
        return directory.getChildFile(
            sanitizeName(name) + ".xml");
    }

    static bool save(const juce::File& file, const juce::ValueTree& state)
    {
        juce::ValueTree wrapper("HarmonicControlPreset");
        wrapper.setProperty("name",
                            file.getFileNameWithoutExtension(), nullptr);
        wrapper.setProperty("formatVersion", kFormatVersion, nullptr);
        wrapper.appendChild(state.createCopy(), nullptr);
        if (auto xml = wrapper.createXml())
            return xml->writeTo(file);
        return false;
    }

    // 返回包装器内的状态节点（类型校验失败返回无效 ValueTree）。
    [[nodiscard]] static juce::ValueTree load(const juce::File& file)
    {
        const auto xml = juce::parseXML(file);
        if (xml == nullptr)
            return {};
        auto wrapper = juce::ValueTree::fromXml(*xml);
        if (!wrapper.isValid()
            || wrapper.getType() != juce::Identifier("HarmonicControlPreset"))
            return {};
        auto state = wrapper.getChild(0);
        if (!state.isValid()
            || state.getType() != juce::Identifier("HarmonicControlStateV1"))
            return {};
        return state;
    }
};
} // namespace harmonicui
