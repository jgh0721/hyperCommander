#pragma once

// Installed product layout, relative to the application directory (ROOT).
// This header is the single source: cmake/ProductLayout.cmake reads the same values.
// 경로는 '/' 구분, ROOT 기준 상대 경로이며 '..'를 쓰지 않는다.
namespace hc::layout
{
    inline constexpr auto PluginHost         = "hc-plugin-host-x64.exe";
    // License notices and source archives, one folder per component.
    inline constexpr auto Licenses           = "Licenses";
    // A plugin package folder is its manifest root and may hold no unpinned DLLs.
    inline constexpr auto HyperSshPackage    = "Addons/WFX/HyperSsh";
    inline constexpr auto SshLibrary         = "Libs/ssh.dll";
    inline constexpr auto TerminalLibrary    = "Libs/ghostty-vt.dll";
    inline constexpr auto HyperTagPackage    = "Addons/WDX/HyperTag";
    inline constexpr auto HeifLibraries      = "Libs/libheif";
    inline constexpr auto ExifToolLibraries = "Libs/ExifTool";
    inline constexpr auto XmpLibraries = "Libs/XMPToolkit";
    inline constexpr auto ChromaprintLibraries = "Libs/Chromaprint";
    // The waifu2x models of the image viewer's AI upscaling. Their engine is downloaded, see ImageUpscaleRuntime.
    inline constexpr auto ImageUpscaleModels = "Libs/ImageUpscale";
    inline constexpr auto IsoImagePackage    = "Addons/WCX/IsoImage";
    inline constexpr auto SevenZipPackage    = "Third-Party/SevenZip";
    inline constexpr auto AlzEggPackage      = "Third-Party/AlzEgg";
    // Holds HyperViewer.dll and its manifest; the manifest's package root is ROOT (helper HyperEditor.exe).
    inline constexpr auto HyperViewerPackage = "Addons/WLX/HyperViewer";
    // rhwp runtime root (ROOT itself: HyperEditorWeb shares the product Qt runtime), and its
    // inventory-pinned bundle relative to that root.
    inline constexpr auto RhwpRuntime        = ".";
    inline constexpr auto RhwpBundle         = "Libs/bundle";
    // Root files the oldest supported updater does not own travel here in packages and
    // inventories; the product copies them to ROOT (tools/update/update-contract.json).
    inline constexpr auto RootCarrier        = "Libs/RootFiles";
    // FFmpeg DLLs of the Qt Multimedia backend. Every updater since v2026.10.18.3 owns Libs/,
    // so they never raise minimumFromVersion; the app preloads them by full path.
    inline constexpr auto FfmpegLibraries    = "Libs/ffmpeg";
}
