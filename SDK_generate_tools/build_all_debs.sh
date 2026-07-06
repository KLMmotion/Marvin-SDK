#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

UBUNTU_VERSIONS=("20.04" "22.04" "24.04")
ARCHITECTURES=("amd64" "arm64")
OUTPUT_DIR="${PROJECT_ROOT}/dist"
PACKAGE_VERSION=""
PACKAGE_NAME="marvin-sdk"
PACKAGE_LABEL=""
DOCKER_IMAGE_PREFIX="ubuntu"
HOST_UID="$(id -u)"
HOST_GID="$(id -g)"

usage() {
  cat <<'USAGE'
Usage:
  ./SDK_generate_tools/build_all_debs.sh
  ./SDK_generate_tools/build_all_debs.sh --ubuntu 22.04 --arch amd64
  ./SDK_generate_tools/build_all_debs.sh --ubuntu 22.04 --arch arm64 --output-dir dist
  ./SDK_generate_tools/build_all_debs.sh --package-label mit

Build Marvin SDK Debian packages in Docker for Ubuntu/architecture matrices.

Defaults:
  Ubuntu versions: 20.04, 22.04, 24.04
  Architectures:   amd64, arm64
  Output dir:      ./dist
  Package label:   auto-detected as "mit" on the MIT branch

Notes:
  - arm64 builds on amd64 hosts require Docker QEMU/binfmt support.
  - GitHub Actions workflow sets QEMU up automatically.
USAGE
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

require_docker() {
  if ! command -v docker >/dev/null 2>&1; then
    echo "Missing docker. Install Docker or run the GitHub Actions workflow." >&2
    exit 1
  fi
}

docker_platform_for_arch() {
  case "$1" in
    amd64)
      echo "linux/amd64"
      ;;
    arm64)
      echo "linux/arm64/v8"
      ;;
    *)
      echo "Unsupported architecture: $1" >&2
      exit 2
      ;;
  esac
}

run_build() {
  local ubuntu_version="$1"
  local architecture="$2"
  local platform
  local container_output_dir
  local version_arg=()
  local label_arg=()

  platform="$(docker_platform_for_arch "${architecture}")"
  container_output_dir="/out/ubuntu${ubuntu_version}/${architecture}"

  if [[ -n "${PACKAGE_VERSION}" ]]; then
    version_arg=(--package-version "${PACKAGE_VERSION}")
  fi

  if [[ -n "${PACKAGE_LABEL}" ]]; then
    label_arg=(--package-label "${PACKAGE_LABEL}")
  fi

  echo "============================================"
  echo "Building Ubuntu ${ubuntu_version} ${architecture}"
  echo "============================================"

  docker run --rm \
    --platform "${platform}" \
    -v "${PROJECT_ROOT}:/work" \
    -v "${OUTPUT_DIR}:/out" \
    -w /work \
    "${DOCKER_IMAGE_PREFIX}:${ubuntu_version}" \
    bash -lc "
      set -euo pipefail
      export DEBIAN_FRONTEND=noninteractive
      apt-get update
      apt-get install -y --no-install-recommends build-essential make dpkg-dev ca-certificates
      ./SDK_generate_tools/generate_sdk.sh \
        --architecture '${architecture}' \
        --package-name '${PACKAGE_NAME}' \
        --output-dir '${container_output_dir}' \
        ${label_arg[*]@Q} \
        ${version_arg[*]@Q}
      chown -R '${HOST_UID}:${HOST_GID}' /out /work/contrlSDK*
    "
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --ubuntu|--ubuntu-version)
      UBUNTU_VERSIONS=("$2")
      shift 2
      ;;
    --arch|--architecture)
      ARCHITECTURES=("$2")
      shift 2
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
      shift 2
      ;;
    --package-label)
      PACKAGE_LABEL="$2"
      shift 2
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

if [[ -z "${PACKAGE_LABEL}" ]]; then
  PACKAGE_LABEL="$(detect_package_label)"
fi

normalize_package_label
validate_package_label

require_docker
mkdir -p "${OUTPUT_DIR}"

for ubuntu_version in "${UBUNTU_VERSIONS[@]}"; do
  for architecture in "${ARCHITECTURES[@]}"; do
    run_build "${ubuntu_version}" "${architecture}"
  done
done

echo ""
echo "Built packages:"
find "${OUTPUT_DIR}" -type f -name '*.deb' | sort
