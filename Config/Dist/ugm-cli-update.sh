#!/usr/bin/env bash
# Updates an existing container, keeping its NVIDIA driver on the same version as the host's. Run inside the
# container, as root.
#
# Arguments:
#   $1 - "N" for the NVIDIA proprietary driver, "M" for Mesa. Asked interactively when absent
#   $2 - the bare NVIDIA driver version of the host, e.g. "610.57.04". Required when $1 is "N"

warn()
{
    echo -e "\x1B[33m${1}\x1B[0m" >&2
}

fail()
{
    echo -e "\x1B[31m${1}\x1B[0m" >&2
    echo "${1}" > /root/error.txt
    exit 1
}

# Packages that exist in the Arch archive answer with "200"; missing ones answer with a "302" redirect rather
# than a 404, so the status code has to be compared exactly instead of being tested for general success.
http_status()
{
    curl -o /dev/null -s -I -w "%{http_code}" --max-time 30 "${1}"
}

archive_url()
{
    local package="${1}" version="${2}" release="${3}"
    echo "https://archive.archlinux.org/packages/${package:0:1}/${package}/${package}-${version}-${release}-x86_64.pkg.tar.zst"
}

# Echoes the highest package release published for the given version, or nothing when that version isn't in the
# archive at all. See the same function in ugm-cli-install.sh for why the release is probed upwards.
latest_release()
{
    local package="${1}" version="${2}" release=1 found=""

    while [ "$(http_status "$(archive_url "${package}" "${version}" "${release}")")" = "200" ]; do
        found="${release}"
        release=$((release + 1))
    done

    echo "${found}"
}

# The driver pin is dropped before the upgrade and written back afterwards. Both are done by rewriting the line
# rather than by substituting into it: the previous pair of substitutions appended to whatever was already on
# the line, so each update left "IgnorePkg = a b = a b" behind and eventually corrupted pacman.conf.
unpin_nvidia()
{
    sed -i '/^[[:space:]]*#\?[[:space:]]*IgnorePkg/d' /etc/pacman.conf
}

pin_nvidia()
{
    unpin_nvidia
    sed -i '/^\[options\]/a IgnorePkg = lib32-nvidia-utils nvidia-utils' /etc/pacman.conf
}

if [ "${1}" != "" ] ; then
  if [ "${1}" == "N" ]; then
    pro=true
    if [ "${2}" != "" ]; then
      nversion="${2}"
    else
      fail "Driver for nvidia GPU not provided"
    fi
  elif [ "${1}" == "M" ]; then
    pro=false
  else
    fail "You're trying to do an automated install but didn't provide the right arguments!"
  fi
else
  while true; do
      echo -e "What video drivers do you use Mesa(AMD/Intel) or NVidia?"
      read -rp "M(mesa)/N(NVidia): " yn
      case $yn in
          [Mm]* ) pro=false;break;;
          [Nn]* ) pro=true;break;;
          * ) echo "Please answer with M(Mesa) or N(NVidia)!";;
      esac
  done

  if "${pro}"; then
    read -rp "Enter the NVIDIA driver version of the host, e.g. 610.57.04: " nversion
    [ -n "${nversion}" ] || fail "No NVIDIA driver version was given"
  fi
fi

ping -c 5 google.com || ping -c 5 google.com || fail "No network connection inside the container"

# The driver must not move during the system upgrade, so the pin stays in place for it and is refreshed below
pacman -Syyu --noconfirm || fail "Couldn't update the system"

if "${pro}"; then
  nvidia_release="$(latest_release nvidia-utils "${nversion}")"
  lib32_release="$(latest_release lib32-nvidia-utils "${nversion}")"

  [ -n "${nvidia_release}" ] || fail "No nvidia-utils package for driver version ${nversion} exists in the Arch archive"
  [ -n "${lib32_release}" ] || fail "No lib32-nvidia-utils package for driver version ${nversion} exists in the Arch archive"

  # Install the nvidia driver and related libraries
  unpin_nvidia
  pacman -U --noconfirm \
      "$(archive_url nvidia-utils "${nversion}" "${nvidia_release}")" \
      "$(archive_url lib32-nvidia-utils "${nversion}" "${lib32_release}")" \
      || { pin_nvidia; fail "Couldn't install the NVIDIA driver packages for version ${nversion}"; }
  pin_nvidia
fi
