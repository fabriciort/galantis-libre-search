#!/bin/sh
# Installs what the build needs in a Debian 13 container.
set -eu
export DEBIAN_FRONTEND=noninteractive
apt-get update -q
apt-get install -qy --no-install-recommends ca-certificates curl gnupg git

# The toolkit comes from the Cutefish repository. Its key is checked before use.
fingerprint=5F527F0CB9764BA0AF99BAE5F4A430BC9E1091A7
key=/usr/share/keyrings/cutefish.asc
curl --proto '=https' -fsSL -o "$key" https://download.cutefish.org/debian/cutefish.asc
found=$(gpg --show-keys --with-colons "$key" | awk -F: '$1 == "fpr" { print $10; exit }')
if [ "$found" != "$fingerprint" ]; then
    echo "The key of the Cutefish repository changed: $found" >&2
    exit 1
fi
echo "deb [signed-by=$key] https://download.cutefish.org/debian trixie-nightly main" \
    > /etc/apt/sources.list.d/cutefish.list
apt-get update -q
apt-get install -qy --no-install-recommends cutefish-toolkit cmake make g++ gettext pkg-config \
    libsqlite3-dev libsquashfs-dev libpipewire-0.3-dev libssl-dev liblzma-dev libegl-dev libgles-dev poppler-utils fonts-inter media-types locales

# A minimal system has no language installed, and gettext needs one.
echo "en_US.UTF-8 UTF-8" > /etc/locale.gen
locale-gen

# On a real system this rule comes from cutefish-core, which would bring the
# whole desktop. Without it the interface text is not drawn in Inter.
cat > /etc/fonts/conf.d/56-cutefish-sans.conf <<'EOF'
<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "fonts.dtd">
<fontconfig>
    <match target="pattern">
        <test qual="any" name="family"><string>sans-serif</string></test>
        <edit name="family" mode="prepend" binding="strong"><string>Inter</string></edit>
    </match>
</fontconfig>
EOF
