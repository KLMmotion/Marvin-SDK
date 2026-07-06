#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if [[ "$(basename "${SCRIPT_DIR}")" == "SDK_generate_tools" ]]; then
  PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
else
  PROJECT_ROOT="${SCRIPT_DIR}"
fi

PREFIX="/usr/local"
SDK_ROOT=""
AUTO_COMPILE=1
MODE="package"
OUTPUT_DIR="${PROJECT_ROOT}"
PACKAGE_NAME="marvin-sdk"
PACKAGE_VERSION=""
PACKAGE_VERSION_SET=0
PACKAGE_LABEL=""
MAINTAINER="Marvin <support@marvin.local>"
ARCHITECTURE=""

usage() {
  cat <<'USAGE'
Usage:
  ./SDK_generate_tools/generate_sdk.sh [--prefix /usr/local] [--sdk-root /path/to/contrlSDK100390001] [--output-dir .]
  ./SDK_generate_tools/generate_sdk.sh --install [--prefix /usr/local] [--sdk-root /path/to/contrlSDK100390001]
  ./SDK_generate_tools/generate_sdk.sh --version [--prefix /usr/local]

Runs the Marvin control SDK makefile first, then builds a Debian package for
headers and libMarvinSDK.so on Ubuntu.

Defaults:
  --prefix          /usr/local
  --sdk-root        auto-detected contrlSDK* directory
  --output-dir      project root directory
  --package-name    marvin-sdk
  --package-version auto-detected from Robot.h SDK_VERSION
  --package-label   auto-detected as "mit" on the MIT branch

After package install:
  sudo apt install ./marvin-sdk_100390001+mit_amd64.deb
  marvin-sdk-version

CMake override examples:
  colcon build --cmake-args -DMARVIN_SDK_ROOT=/usr/local
  MARVIN_SDK_ROOT=/opt/marvinsdk colcon build

Legacy direct install:
  ./SDK_generate_tools/generate_sdk.sh --install
USAGE
}

find_default_sdk_root() {
  local match
  match="$(find "${PROJECT_ROOT}" -maxdepth 2 -type f -name makefile -path '*/contrlSDK*/*' | sort | head -n 1)"
  if [[ -n "${match}" ]]; then
    cd "$(dirname "${match}")" && pwd
    return
  fi

  match="$(find "${PROJECT_ROOT}" -maxdepth 2 -type f -name MarvinSDK.h | sort | head -n 1)"
  if [[ -n "${match}" ]]; then
    cd "$(dirname "${match}")" && pwd
  fi
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --prefix)
      PREFIX="$2"
      shift 2
      ;;
    --sdk-root)
      SDK_ROOT="$(cd "$2" && pwd)"
      shift 2
      ;;
    --no-compile)
      AUTO_COMPILE=0
      shift
      ;;
    --output-dir)
      OUTPUT_DIR="$(mkdir -p "$2" && cd "$2" && pwd)"
      shift 2
      ;;
    --package-name)
      PACKAGE_NAME="$2"
      shift 2
      ;;
    --package-version)
      PACKAGE_VERSION="$2"
      PACKAGE_VERSION_SET=1
      shift 2
      ;;
    --package-label)
      PACKAGE_LABEL="$2"
      shift 2
      ;;
    --maintainer)
      MAINTAINER="$2"
      shift 2
      ;;
    --architecture)
      ARCHITECTURE="$2"
      shift 2
      ;;
    --install)
      MODE="install"
      shift
      ;;
    --version)
      MODE="version"
      shift
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      echo "Unknown argument: $1" >&2
      usage >&2
      exit 2
      ;;
  esac
done

if [[ -z "${SDK_ROOT}" ]]; then
  SDK_ROOT="$(find_default_sdk_root)"
fi

if [[ -z "${SDK_ROOT}" ]]; then
  echo "Missing Marvin SDK root. Use --sdk-root /path/to/contrlSDK100390001." >&2
  exit 1
fi

SDK_LIB_SRC="${SDK_ROOT}/libMarvinSDK.so"
DEST_INCLUDE="${PREFIX}/include/marvinsdk"
DEST_LIB_DIR="${PREFIX}/lib"
DEST_LIB="${DEST_LIB_DIR}/libMarvinSDK.so"
DEST_BIN_DIR="${PREFIX}/bin"
DEST_VERSION_TOOL="${DEST_BIN_DIR}/marvin-sdk-version"

SUDO=()

configure_sudo() {
  if [[ "$(id -u)" -eq 0 ]]; then
    SUDO=()
    return
  fi

  if [[ -d "${PREFIX}" && -w "${PREFIX}" ]]; then
    SUDO=()
    return
  fi

  if [[ ! -e "${PREFIX}" && -w "$(dirname "${PREFIX}")" ]]; then
    SUDO=()
    return
  fi

  SUDO=(sudo)
}

require_sources() {
  if [[ ! -f "${SDK_LIB_SRC}" ]]; then
    echo "Missing SDK library: ${SDK_LIB_SRC}" >&2
    exit 1
  fi

  if [[ ! -f "${SDK_ROOT}/MarvinSDK.h" ]]; then
    echo "Missing SDK headers under: ${SDK_ROOT}" >&2
    exit 1
  fi
}

detect_package_version() {
  local version_header="${SDK_ROOT}/Robot.h"
  local version

  if [[ -f "${version_header}" ]]; then
    version="$(awk '/#define[[:space:]]+SDK_VERSION/ { gsub(/[^0-9]/, "", $3); print $3; exit }' "${version_header}")"
    if [[ -n "${version}" ]]; then
      echo "${version}"
      return
    fi
  fi

  if [[ "${SDK_ROOT}" =~ contrlSDK([0-9]+)$ ]]; then
    echo "${BASH_REMATCH[1]}"
    return
  fi

  echo "1.0.0"
}

detect_git_branch() {
  if command -v git >/dev/null 2>&1; then
    git -C "${PROJECT_ROOT}" rev-parse --abbrev-ref HEAD 2>/dev/null || true
    return
  fi

  local git_dir="${PROJECT_ROOT}/.git"
  local head_file
  local head

  if [[ -f "${git_dir}" ]]; then
    git_dir="$(awk '/^gitdir:/ { print $2; exit }' "${git_dir}")"
    if [[ "${git_dir}" != /* ]]; then
      git_dir="${PROJECT_ROOT}/${git_dir}"
    fi
  fi

  head_file="${git_dir}/HEAD"
  if [[ ! -f "${head_file}" ]]; then
    return
  fi

  IFS= read -r head < "${head_file}" || return
  if [[ "${head}" == ref:\ refs/heads/* ]]; then
    echo "${head#ref: refs/heads/}"
  fi
}

detect_package_label() {
  local branch
  branch="$(detect_git_branch)"
  if [[ "${branch,,}" == "mit" ]]; then
    echo "mit"
  fi
}

normalize_package_label() {
  PACKAGE_LABEL="${PACKAGE_LABEL,,}"
}

validate_package_label() {
  if [[ -z "${PACKAGE_LABEL}" ]]; then
    return
  fi

  if [[ ! "${PACKAGE_LABEL}" =~ ^[a-z0-9.+~]+$ ]]; then
    echo "Invalid package label: ${PACKAGE_LABEL}" >&2
    echo "Use only letters, digits, '.', '+', or '~'." >&2
    exit 2
  fi
}

apply_package_label() {
  local version="$1"

  if [[ -z "${PACKAGE_LABEL}" || "${version}" == *"${PACKAGE_LABEL}"* ]]; then
    echo "${version}"
    return
  fi

  echo "${version}+${PACKAGE_LABEL}"
}

run_linux_auto_compile() {
  if [[ "${AUTO_COMPILE}" -eq 0 ]]; then
    return
  fi

  if [[ ! -f "${SDK_ROOT}/makefile" ]]; then
    echo "Missing makefile under: ${SDK_ROOT}" >&2
    exit 1
  fi

  if ! command -v make >/dev/null 2>&1; then
    echo "Missing make. Install build tools first: sudo apt install build-essential" >&2
    exit 1
  fi

  if ! command -v g++ >/dev/null 2>&1; then
    echo "Missing g++. Install a compiler first: sudo apt install build-essential" >&2
    exit 1
  fi

  echo "Building Marvin SDK: ${SDK_ROOT}/makefile"
  rm -f "${SDK_LIB_SRC}"
  make -C "${SDK_ROOT}" -f makefile
}

validate_library_architecture() {
  local architecture="$1"
  local machine
  local expected

  if ! command -v readelf >/dev/null 2>&1; then
    echo "Warning: readelf is not available; skipping libMarvinSDK.so architecture validation." >&2
    return
  fi

  machine="$(LC_ALL=C readelf -h "${SDK_LIB_SRC}" | awk -F: '/Machine:/ { sub(/^[[:space:]]+/, "", $2); print $2; exit }')"

  case "${architecture}" in
    amd64)
      expected="Advanced Micro Devices X86-64"
      ;;
    arm64)
      expected="AArch64"
      ;;
    *)
      return
      ;;
  esac

  if [[ "${machine}" != "${expected}" ]]; then
    echo "libMarvinSDK.so architecture mismatch." >&2
    echo "  package architecture: ${architecture}" >&2
    echo "  expected ELF machine: ${expected}" >&2
    echo "  actual ELF machine:   ${machine}" >&2
    echo "Rebuild inside the target architecture container, or omit --no-compile." >&2
    exit 1
  fi
}

install_headers() {
  local dest_include="$1"
  local header
  local relative
  local target

  while IFS= read -r header; do
    relative="${header#${SDK_ROOT}/}"
    target="${dest_include}/${relative}"
    "${SUDO[@]}" install -d "$(dirname "${target}")"
    "${SUDO[@]}" install -m 0644 "${header}" "${target}"
  done < <(find "${SDK_ROOT}" -maxdepth 1 -type f -name '*.h' | sort)
}

write_version_source() {
  local output="$1"
  cat > "${output}" <<'CPP'
#include <iostream>
#include "Robot.h"

#ifndef MARVIN_SDK_PACKAGE_VERSION
#define MARVIN_SDK_STRINGIFY_INNER(value) #value
#define MARVIN_SDK_STRINGIFY(value) MARVIN_SDK_STRINGIFY_INNER(value)
#define MARVIN_SDK_PACKAGE_VERSION MARVIN_SDK_STRINGIFY(SDK_VERSION)
#endif

int main()
{
    std::cout << "Marvin SDK version: " << MARVIN_SDK_PACKAGE_VERSION << std::endl;
    return 0;
}
CPP
}

build_version_tool() {
  local output="$1"
  local include_root="${2:-${DEST_INCLUDE}}"
  local lib_dir="${3:-${DEST_LIB_DIR}}"
  local tmpdir
  tmpdir="$(mktemp -d)"

  write_version_source "${tmpdir}/marvin_sdk_version.cpp"
  g++ -std=c++17 -DCMPL_LIN "${tmpdir}/marvin_sdk_version.cpp" \
    "-DMARVIN_SDK_PACKAGE_VERSION=\"${PACKAGE_VERSION}\"" \
    -I"${include_root}" \
    -o "${output}"
  rm -rf "${tmpdir}"
}

print_version() {
  if [[ -x "${DEST_VERSION_TOOL}" ]]; then
    "${DEST_VERSION_TOOL}"
    return
  fi

  echo "Version tool is not installed: ${DEST_VERSION_TOOL}" >&2
  echo "Run install first: ./SDK_generate_tools/generate_sdk.sh --prefix ${PREFIX}" >&2
  exit 1
}

install_sdk() {
  run_linux_auto_compile
  require_sources
  configure_sudo

  echo "Installing Marvin SDK to ${PREFIX}"
  "${SUDO[@]}" install -d "${DEST_INCLUDE}" "${DEST_LIB_DIR}" "${DEST_BIN_DIR}"
  install_headers "${DEST_INCLUDE}"
  "${SUDO[@]}" install -m 0644 "${SDK_LIB_SRC}" "${DEST_LIB}"

  local tmp_tool
  tmp_tool="$(mktemp)"
  build_version_tool "${tmp_tool}"
  "${SUDO[@]}" install -m 0755 "${tmp_tool}" "${DEST_VERSION_TOOL}"
  rm -f "${tmp_tool}"

  if command -v ldconfig >/dev/null 2>&1 && \
    [[ "${DEST_LIB_DIR}" == "/usr/local/lib" || "${DEST_LIB_DIR}" == "/usr/lib" || "${DEST_LIB_DIR}" == /usr/lib/* ]]; then
    "${SUDO[@]}" ldconfig
  fi

  echo "Installed:"
  echo "  headers: ${DEST_INCLUDE}"
  echo "  library: ${DEST_LIB}"
  echo "  version: ${DEST_VERSION_TOOL}"
  "${DEST_VERSION_TOOL}"
}

detect_architecture() {
  if [[ -n "${ARCHITECTURE}" ]]; then
    echo "${ARCHITECTURE}"
    return
  fi

  if command -v dpkg >/dev/null 2>&1; then
    dpkg --print-architecture
    return
  fi

  case "$(uname -m)" in
    x86_64)
      echo "amd64"
      ;;
    aarch64|arm64)
      echo "arm64"
      ;;
    armv7l)
      echo "armhf"
      ;;
    *)
      echo "all"
      ;;
  esac
}

package_installed_size_kb() {
  local package_root="$1"
  du -sk "${package_root}" | awk '{print $1}'
}

write_control_file() {
  local debian_dir="$1"
  local package_root="$2"
  local architecture="$3"
  local installed_size
  installed_size="$(package_installed_size_kb "${package_root}")"

  cat > "${debian_dir}/control" <<CONTROL
Package: ${PACKAGE_NAME}
Version: ${PACKAGE_VERSION}
Section: libs
Priority: optional
Architecture: ${architecture}
Maintainer: ${MAINTAINER}
Installed-Size: ${installed_size}
Description: Marvin C SDK runtime library and headers
 Provides libMarvinSDK.so, C/C++ SDK headers, and the marvin-sdk-version helper.
CONTROL
}

write_maintainer_scripts() {
  local debian_dir="$1"

  cat > "${debian_dir}/postinst" <<'POSTINST'
#!/bin/sh
set -e

if command -v ldconfig >/dev/null 2>&1; then
  ldconfig
fi

exit 0
POSTINST

  cat > "${debian_dir}/postrm" <<'POSTRM'
#!/bin/sh
set -e

if command -v ldconfig >/dev/null 2>&1; then
  ldconfig
fi

exit 0
POSTRM

  chmod 0755 "${debian_dir}/postinst" "${debian_dir}/postrm"
}

build_deb_package() {
  run_linux_auto_compile
  require_sources

  if ! command -v dpkg-deb >/dev/null 2>&1; then
    echo "Missing dpkg-deb. Install dpkg-dev first: sudo apt install dpkg-dev" >&2
    exit 1
  fi

  if ! command -v g++ >/dev/null 2>&1; then
    echo "Missing g++. Install a compiler first: sudo apt install build-essential" >&2
    exit 1
  fi

  local architecture
  local package_root
  local debian_dir
  local staged_prefix
  local staged_include
  local staged_lib_dir
  local staged_bin_dir
  local package_file

  architecture="$(detect_architecture)"
  validate_library_architecture "${architecture}"
  package_root="$(mktemp -d)"
  chmod 0755 "${package_root}"
  debian_dir="${package_root}/DEBIAN"
  staged_prefix="${package_root}${PREFIX}"
  staged_include="${staged_prefix}/include/marvinsdk"
  staged_lib_dir="${staged_prefix}/lib"
  staged_bin_dir="${staged_prefix}/bin"
  package_file="${OUTPUT_DIR}/${PACKAGE_NAME}_${PACKAGE_VERSION}_${architecture}.deb"

  mkdir -p "${OUTPUT_DIR}"
  install -d -m 0755 "${debian_dir}" "${staged_include}" "${staged_lib_dir}" "${staged_bin_dir}"
  SUDO=()

  install_headers "${staged_include}"
  install -m 0644 "${SDK_LIB_SRC}" "${staged_lib_dir}/libMarvinSDK.so"
  build_version_tool "${staged_bin_dir}/marvin-sdk-version" "${staged_include}" "${staged_lib_dir}"
  chmod 0755 "${staged_bin_dir}/marvin-sdk-version"

  write_control_file "${debian_dir}" "${package_root}" "${architecture}"
  write_maintainer_scripts "${debian_dir}"

  dpkg-deb --build --root-owner-group "${package_root}" "${package_file}"
  rm -rf "${package_root}"

  echo "Built Debian package: ${package_file}"
  echo "Install with:"
  echo "  sudo apt install ${package_file}"
}

if [[ "${PACKAGE_VERSION_SET}" -eq 0 ]]; then
  PACKAGE_VERSION="$(detect_package_version)"
fi

if [[ -z "${PACKAGE_LABEL}" ]]; then
  PACKAGE_LABEL="$(detect_package_label)"
fi

normalize_package_label
validate_package_label
PACKAGE_VERSION="$(apply_package_label "${PACKAGE_VERSION}")"

case "${MODE}" in
  package)
    build_deb_package
    ;;
  install)
    install_sdk
    ;;
  version)
    print_version
    ;;
esac
