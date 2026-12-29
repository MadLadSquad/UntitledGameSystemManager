#!/usr/bin/env bash
# Installs the gaming stack inside a freshly created Arch container. Run inside the container, as root.
#
# Arguments:
#   $1 - "N" for the NVIDIA proprietary driver, anything else for Mesa
#   $2 - the bare NVIDIA driver version of the host, e.g. "610.57.04". Only read when $1 is "N"
#
# The container has to end up with the same NVIDIA driver version as the host, which is why the version is
# passed in rather than resolved here.

info()
{
    echo -e "\x1B[32m---------------------------------------------------------------------------\x1B[0m"
    echo -e "\x1B[32m${1}\x1B[0m"
    echo -e "\x1B[32m---------------------------------------------------------------------------\x1B[0m"
}

warn()
{
    echo -e "\x1B[33m${1}\x1B[0m" >&2
}

# Aborts the installation. The message is also left in /root/error.txt so it can be read out of the container
# after the fact.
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
# archive at all. The release counter starts at 1, so a version whose first release is missing has no packages
# to install - the previous version of this loop decremented unconditionally and built a "-0-" URL that could
# never resolve.
latest_release()
{
    local package="${1}" version="${2}" release=1 found=""

    while [ "$(http_status "$(archive_url "${package}" "${version}" "${release}")")" = "200" ]; do
        found="${release}"
        release=$((release + 1))
    done

    echo "${found}"
}

# Pins the driver packages to the version installed here, so that a later system upgrade inside the container
# cannot pull the driver away from the host's version. The line is rewritten from scratch on every run because
# the substitutions this replaces appended to whatever was already there, growing the entry on each run.
pin_nvidia()
{
    sed -i '/^[[:space:]]*#\?[[:space:]]*IgnorePkg/d' /etc/pacman.conf
    sed -i '/^\[options\]/a IgnorePkg = lib32-nvidia-utils nvidia-utils' /etc/pacman.conf
}

info "Starting container installation!"

# A failed network check has to stop the whole script. Running it in a subshell only exited the subshell, and
# the installation carried on without a network connection.
ping -c 5 google.com || ping -c 5 google.com || fail "No network connection inside the container"

pacman -Syyu --noconfirm || pacman -Syu --noconfirm

# Setup 32 bit
sed -i '/^#\[multilib\]$/ {N; s/#\[multilib\]\n#Include = \/etc\/pacman.d\/mirrorlist/\[multilib\]\nInclude = \/etc\/pacman.d\/mirrorlist/g}' /etc/pacman.conf
pacman -Syyu --noconfirm wget vim curl || fail "Couldn't install the base utilities"

info "Installing drivers!"

if [ "${1}" != 'N' ]; then
    pacman -S --noconfirm mesa lib32-mesa || fail "Couldn't install the Mesa drivers"
else
    [ -n "${2}" ] || fail "No NVIDIA driver version was passed to the installation script"

    nvidia_release="$(latest_release nvidia-utils "${2}")"
    lib32_release="$(latest_release lib32-nvidia-utils "${2}")"

    [ -n "${nvidia_release}" ] || fail "No nvidia-utils package for driver version ${2} exists in the Arch archive"
    [ -n "${lib32_release}" ] || fail "No lib32-nvidia-utils package for driver version ${2} exists in the Arch archive"

    pacman -U --noconfirm \
        "$(archive_url nvidia-utils "${2}" "${nvidia_release}")" \
        "$(archive_url lib32-nvidia-utils "${2}" "${lib32_release}")" \
        || fail "Couldn't install the NVIDIA driver packages for version ${2}"

    pin_nvidia
fi

info "Installing steam, firefox, lutris, wine, winetricks and python!"

pacman -S --noconfirm pulseaudio steam lutris firefox wine winetricks python-pip python-pipx python-setuptools python-virtualenv mpv thunar kitty vim ibus git base-devel \
    || fail "Couldn't install the gaming stack"

# Create an ubuntu user on arch for compatibility reasons lmao
id -u ubuntu > /dev/null 2>&1 || useradd -m ubuntu || fail "Couldn't create the ubuntu user"
usermod -G wheel,audio,video ubuntu
chown ubuntu:ubuntu /home/ubuntu

# Install protontricks trough pipx
pipx install protontricks && pipx ensurepath

sed -i 's/; enable-shm = yes/enable-shm = no/g' /etc/pulse/client.conf
sed -i 's/autospawn = no/autospawn = yes/g' /etc/pulse/client.conf

# "xwayland" is not a package name on Arch, the X server for Wayland ships as "xorg-xwayland". pacman installs
# nothing at all when one name in the list is unknown, so the typo used to cost every package on this line.
pacman -S --noconfirm xdg-utils git perl-file-mimeinfo dolphin xorg-xwayland weston mutter \
    || fail "Couldn't install the desktop integration packages"

# Set locale to en_US
sed -i 's/#en_US.UTF-8 UTF-8/en_US.UTF-8 UTF-8/g' /etc/locale.gen
locale-gen
localectl set-locale LANG=en_US.UTF-8
unset LANG
[ -f /etc/profile.d/locale.sh ] && source /etc/profile.d/locale.sh

# Adds needed user directories
su ubuntu -c "xdg-user-dirs-update"

# Install some utility client applications. These are conveniences rather than part of the gaming stack, so a
# package that has gone missing from the repositories only costs a warning. "vscode" was such a name - the
# editor is packaged as "code" - and it silently took the whole line down with it.
pacman -S --noconfirm dolphin code gimp discord teamspeak3 pacman-contrib base-devel reflector rsync papirus-icon-theme breeze-gtk kde-gtk-config \
    || warn "Couldn't install some of the optional utility applications, continuing anyway"
