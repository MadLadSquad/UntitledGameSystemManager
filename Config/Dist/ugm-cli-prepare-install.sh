#!/usr/bin/env bash
# Prepares the host for running containerised games: enables the Incus daemon, raises the file and memory
# limits it needs, maps the subordinate id ranges and opens X11 and PulseAudio to the containers.
#
# Run as root. Safe to run more than once - every change below is applied only when it isn't already there.

# Marks the block this script appends to /etc/security/limits.conf, so that a second run recognises its own
# work instead of appending it again. The previous version deleted the last line of the file before appending,
# which ate a real limits entry every time it ran.
readonly LIMITS_MARKER="# UntitledGameSystemManager limits"

if [ "$1" == "--name" ] && [ "$2" != "" ]; then
  user="$2"
else
  read -rp "Enter the name of your regular user: " user

  while true; do
      echo -e "Make sure that you have incus and lxc installed as well as that you're running this as root!"
      read -rp "Start installation? Y(Yes)/N(No): " yn
      case $yn in
          [Yy]* ) break;;
          [Nn]* ) exit;;
          * ) echo "Please answer with Y(Yes) or N(No)!";;
      esac
  done
fi

if [[ "$(whoami)" != "root" ]]; then
  echo "You need to be root to run this script"
  exit 1
fi

if ! id -u "${user}" > /dev/null 2>&1; then
  echo "No such user: ${user}"
  exit 1
fi

# Enable Incus daemon
rc-update add incus default &> /dev/null || systemctl enable incus.service

# Raise the limits Incus needs. Appended as one marked block so re-running leaves a single copy behind.
if ! grep -qF "${LIMITS_MARKER}" /etc/security/limits.conf; then
  cat >> /etc/security/limits.conf << EOF

${LIMITS_MARKER}
*       soft    nofile  1048576
*       hard    nofile  1048576
root    soft    nofile  1048576
root    hard    nofile  1048576
*       soft    memlock unlimited
*       hard    memlock unlimited
EOF
fi

# Map the subordinate uid/gid ranges the privileged containers need. Appending these unconditionally left a
# duplicate range on every run, which Incus rejects.
grep -qxF "root:1000000:1000000000" /etc/subuid || echo "root:1000000:1000000000" >> /etc/subuid
grep -qxF "root:1000000:1000000000" /etc/subgid || echo "root:1000000:1000000000" >> /etc/subgid

# Add the user listed by the user to the incus group
usermod -a -G incus,incus-admin "${user}"

# Start the incus service
/etc/init.d/incus start &> /dev/null || systemctl start incus.service

su "${user}" -c "(xhost +local: | grep 'access control disabled' || xhost +local:) && exit"

# This complicated line checks if the needed string is there, if it is continue, if it's not add it, restart pulseaudio and continue
if [[ -e /etc/pulse/default.pa ]]; then
  (grep "load-module module-native-protocol-unix auth-anonymous=1" /etc/pulse/default.pa &> /dev/null && echo -e "\x1B[32mPulseAudio already installed!\x1B[0m") || (sed -i "s/load-module module-native-protocol-unix/& auth-anonymous=1/" /etc/pulse/default.pa && su "${user}" -c "killall pulseaudio && pulseaudio &> /dev/null & disown && exit")
else
  echo "load-module module-native-protocol-unix auth-anonymous=1" > /etc/pulse/default.pa
fi

# Start incus init with everything being default with the exception of the storage backend. A daemon that has
# already been initialised rejects this, which is expected on a re-run and not a failure.
incus admin init --auto --storage-backend=dir || echo -e "\x1B[33mIncus is already initialised, keeping the existing configuration\x1B[0m"

# Disable IPv6 because it messes up some configurations' network connectivity
incus network set incusbr0 ipv6.nat=false
incus network set incusbr0 ipv6.address=none

# Restart Incus so that the network changes can take effect
/etc/init.d/incus restart &> /dev/null || systemctl restart incus.service

echo -e "\x1B[32mPre-install finished successfully!\x1B[0m"
echo -e "\x1B[32mAdd the following path to your PATH environment variable in order for scripts to work: ~/.config/UntitledGameSystemManager/scripts/\x1B[0m"
