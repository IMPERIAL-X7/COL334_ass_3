#!/bin/bash
# Creates the four internal networks (LAN A, LAN B, LAN C, Link D) in libvirt.
# No <forward> element = isolated (no route anywhere), and no <ip> element =
# the host gets no address on it and there is no DHCP server. Exactly the
# "isolated internal network" the assignment asks for (§1.5).
set -e
for net in lanA lanB lanC linkD; do
    xml=$(mktemp)
    cat > "$xml" <<XML
<network>
  <name>$net</name>
  <bridge name="br-$net" stp="off" delay="0"/>
</network>
XML
    virsh -c qemu:///system net-define "$xml"
    virsh -c qemu:///system net-autostart "$net"
    virsh -c qemu:///system net-start "$net"
    rm "$xml"
done
virsh -c qemu:///system net-list --all
