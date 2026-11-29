# MecchaCamouflage 交接文档

## 1. 仓库与环境

- 上游：<https://github.com/acentrist/MecchaCamouflage>
- fork（CI/发布）：<https://github.com/airesein/MecchaCamouflage>
- 游戏：MECCHA CHAMELEON，UE 5.6.1
- .NET：`.build\tools\dotnet`（10.0.404）；构建时需把该目录加入 `PATH`
- 子模块：`third_party/minhook`（原生构建必需）

## 2. 当前功能范围

- 六体型已支持：`round / cube / fukuyoka / mecho / octopus / porigon`。
- Image Paint：1024x512 四面画布、Body type、Save/Load 图像预设、Start / Stop /
  Preview / Unpreview。
- Normal Paint：Start / Stop / Preview / Unpreview。
- ESP、语言、主题、热键、日志等设置保持不变。
- Image Paint 新增 **Front head brush size**：仅作用于前面板（front face）的
  head 区域；`0` 表示继承普通 Image Paint 笔刷大小，正数范围 1–20 texel。
- 已移除：Reuse Paint、Export Paint、`.mcpaint` 归档、笔画录制/导出/回放、
  packed batch、stroke interpolation 及其 UI/命令/测试/文档。

## 3. 目录与关键文件

- 原生：
  - `src/native/bridge/bridge.cpp`：桥、`paint_full_route`、`image_guide`、
    Image Paint 四面规划、`PaintAtUVWithBrush`、mesh 采样、front head 笔刷。
  - `src/native/include/sdk.hpp`：`FPaintStroke` / `FPaintChannelData` /
    `FRuntimeBrushSettings` / 字段偏移。
  - `src/native/include/runtime_contract.hpp`：replay/paint 规划契约。
- C# Controller：
  - `HostSession.cs`：设置、Image Paint 运行、Preview/Unpreview、进度。
  - `UiContracts.cs`：UI 快照。
- Core：
  - `Models.cs`：六体型、`ImagePaintSettings`（含 `FrontHeadBrushSizeTexels`）。
  - `BridgePayloadBuilder.cs`：`paint_full_route` 请求。
  - `Localization/Strings.json`：16 种语言。
- WebHost：
  - `MainForm.cs`：命令分发。
  - `web/app.js` / `index.html` / `styles.css`：Image 编辑器与手动绘制按钮。
- 测试：`src/csharp/MecchaCamouflage.Tests/Program.cs`。
- 脚本：`scripts/build.ps1`、`scripts/mesh.ps1`、
  `scripts/refresh-image-reference-profile.ps1`。
- 资源：`resources/mesh-profiles/*.mesh-profile-v2.json`、
  `*.image-profile-v2.json`。

## 4. Image Paint 与 front head 笔刷

- 画布：`1024x512` RGBA；原生按 front/right/back/left 四个 tile 映射。
- `ImagePaintSettings.FrontHeadBrushSizeTexels` 默认 `0`；`>0` 时合法范围
  1–20，`ClampDraft` 会夹紧。
- 请求字段：`image_paint_front_head_brush_size_texels`。
- 原生在四面规划后识别 `image_face_tile == 0`（front）且
  `body_region == "head"` 的样本，仅这些样本使用 head 笔刷；其余样本使用普通
  Image Paint 笔刷。无法获得 profile/body region 时回退普通笔刷，并在元数据
  与日志中说明原因。
- 诊断字段：`image_paint_front_head_brush_size_texels`、
  `image_paint_front_head_detection_available`、
  `image_paint_front_head_detection_source`、
  `image_paint_front_head_samples`、`image_paint_front_head_strokes`。

## 5. 运行契约（build 2026-11-16）

- GUObjectArray RVA：`0xB2A9620`
- GNames RVA：`0xB555CC0`
- GMalloc RVA：`0xB5FB5D8`
- `PaintAtUVWithBrush` 参数：`Uv, ChannelData, BrushSettings, Channel`；生产只走该 RPC。
- AMRE 通道 7：`R=Metallic`、`G=Roughness`、`B=Emissive`。
- `ImportChannelFromBytes` 只用于 Image Paint Preview/Unpreview。
- 游戏单次 paint 请求上限 900 秒。

## 6. 构建、测试

```powershell
$env:PATH = (Resolve-Path '.build\tools\dotnet').Path + ';' + $env:PATH
$env:LOCALAPPDATA = (Resolve-Path '.build\temp-localappdata').Path
powershell -NoProfile -ExecutionPolicy Bypass -File '.\scripts\build.ps1' -Version local-test -BuildMode DevLooseSelfContained

& .build\tools\dotnet\dotnet.exe run --project 'src\csharp\MecchaCamouflage.Tests\MecchaCamouflage.Tests.csproj' -c Release
```

构建脚本会先运行 C# 测试、再编译并运行原生 transform validation 测试，最后编译
`runtime-bridge.dll` / `runtime-injector.exe` 并发布 WebHost。

## 7. 注意事项

- Image Paint 的 Preview/Unpreview 依赖内部本地纹理导入/快照，不是生产同步路径。
- 生产同步只走 `PaintAtUVWithBrush`，由游戏自己复制。
- 第三方注入工具本身有账号/封禁风险。
- 构建/测试时 `dotnet` 必须在 `PATH`；本地测试使用隔离的 `LOCALAPPDATA`。
