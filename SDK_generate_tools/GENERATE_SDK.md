# generate_sdk.sh 使用说明

`generate_sdk.sh` 用于在 Linux 下自动编译 Marvin 控制 SDK，并生成可安装的 Debian 包。

默认执行时会完成三件事：

1. 自动查找 `contrlSDK*` 目录并运行其中的 `makefile`
2. 编译生成 `libMarvinSDK.so`
3. 把 C SDK 头文件、`libMarvinSDK.so` 和 `marvin-sdk-version` 打成 `.deb`

## 快速使用

在 `marvin_sdk` 仓库根目录执行：

```bash
./SDK_generate_tools/generate_sdk.sh
```

当前目录结构下，脚本会自动找到：

```text
contrlSDK100390001
```

生成的 deb 默认放在仓库根目录，例如：

```text
marvin-sdk_100390001+mit_amd64.deb
```

安装：

```bash
sudo apt install ./marvin-sdk_100390001+mit_amd64.deb
```

安装后验证：

```bash
marvin-sdk-version
```

## 依赖

需要系统里有：

```bash
sudo apt install build-essential make dpkg-dev
```

其中：

- `g++` 用于编译 SDK 动态库和 `marvin-sdk-version`
- `make` 用于执行 `contrlSDK*` 下的 `makefile`
- `dpkg-deb` 用于生成 `.deb` 包

## 常用参数

### 指定输出目录

```bash
./SDK_generate_tools/generate_sdk.sh --output-dir dist
```

生成结果示例：

```text
dist/marvin-sdk_100390001+mit_amd64.deb
```

### 跳过自动编译，只打包现有 so

```bash
./SDK_generate_tools/generate_sdk.sh --no-compile
```

适用于已经手动运行过 `make -C contrlSDK100390001 -f makefile`，只想重新生成 deb 的情况。

### 指定 SDK 根目录

`--sdk-root` 指向控制 SDK 目录：

```bash
./SDK_generate_tools/generate_sdk.sh --sdk-root contrlSDK100390001
```

### 指定安装前缀

默认安装到 `/usr/local`：

```text
/usr/local/include/marvinsdk
/usr/local/lib/libMarvinSDK.so
/usr/local/bin/marvin-sdk-version
```

如果希望 deb 安装到其他路径，例如 `/opt/marvinsdk`：

```bash
./SDK_generate_tools/generate_sdk.sh --prefix /opt/marvinsdk
```

安装后使用 CMake 时可指定：

```bash
MARVIN_SDK_ROOT=/opt/marvinsdk colcon build
```

### 指定包名或版本号

```bash
./SDK_generate_tools/generate_sdk.sh --package-name marvin-sdk --package-version 100390001
```

### 指定或自动追加 package label

在 `MIT` 分支执行时，脚本会自动追加 `mit` label：

```text
marvin-sdk_100390001+mit_amd64.deb
Marvin SDK version: 100390001+mit
```

也可以显式指定：

```bash
./SDK_generate_tools/generate_sdk.sh --package-label mit
```

如果不指定 `--package-version`，当前脚本会优先从：

```text
contrlSDK*/Robot.h
```

读取：

```c
SDK_VERSION
```

如果没有读到这个宏，才会从路径里的 SDK 目录名，例如 `contrlSDK100390001`，取 `100390001` 作为版本号。

## 直接安装模式

除了生成 deb，也可以直接安装到本机：

```bash
./SDK_generate_tools/generate_sdk.sh --install
```

如果默认安装到 `/usr/local`，通常需要 sudo 权限；脚本会在需要时调用 `sudo`。

## 查看已安装版本

```bash
./SDK_generate_tools/generate_sdk.sh --version
```

该命令会调用已安装的：

```text
/usr/local/bin/marvin-sdk-version
```

如果还没有安装，会提示先安装。

## 典型流程

```bash
./SDK_generate_tools/generate_sdk.sh
sudo apt install ./marvin-sdk_100390001+mit_amd64.deb
marvin-sdk-version
```

## 多系统多架构构建

如果需要同时生成 Ubuntu 20.04、22.04、24.04 的 `amd64` 和 `arm64` 包，使用：

```bash
./SDK_generate_tools/build_all_debs.sh
```

该脚本通过 Docker 在对应 Ubuntu 容器中编译，输出目录为：

```text
dist/
  ubuntu20.04/
    amd64/*.deb
    arm64/*.deb
  ubuntu22.04/
    amd64/*.deb
    arm64/*.deb
  ubuntu24.04/
    amd64/*.deb
    arm64/*.deb
```

只构建一个目标：

```bash
./SDK_generate_tools/build_all_debs.sh --ubuntu 22.04 --arch arm64
```

在 `MIT` 分支执行时，多架构构建同样会自动追加 `mit` label；也可以显式传入：

```bash
./SDK_generate_tools/build_all_debs.sh --package-label mit
```

在 amd64 机器上构建 arm64 需要 Docker QEMU/binfmt 支持。GitHub Actions 中已经自动配置 QEMU。

## GitHub Actions 自动构建

已提供 workflow：

```text
.github/workflows/build-sdk-debs.yml
```

触发方式：

- 手动运行 `workflow_dispatch`
- 推送 `v*` tag，例如 `v100390001`

Actions 会构建 6 个目标：

```text
ubuntu20.04 amd64
ubuntu20.04 arm64
ubuntu22.04 amd64
ubuntu22.04 arm64
ubuntu24.04 amd64
ubuntu24.04 arm64
```

每个目标会作为 GitHub Actions artifact 上传；tag 或手动选择发布时会同步上传到 GitHub Release。
