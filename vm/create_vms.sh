#!/bin/bash
# Creates the four VMs as copy-on-write clones of the base VM's disk (each
# clone only stores what changes, so they take little space), attached ONLY
# to their internal networks, in this order (Table 1 of the assignment):
#   client: lanA, linkD     r1: lanA, lanB     r2: lanB, lanC, linkD     server: lanC
# Run on the host after the base VM is shut down.
# NIC model e1000 (emulated Intel card, like VirtualBox's) and NOT virtio:
# with virtio, Linux leaves TCP checksums unfinished between VMs (checksum
# offload), and our TCP correctly drops such packets (T4). e1000 computes
# real checksums.
set -e
IMG=/var/lib/libvirt/images
make_vm() {  # make_vm NAME MEMORY_MB NETWORK...
    local name=$1 mem=$2
    shift 2
    local nets=()
    for n in "$@"; do
        nets+=(--network "network=$n,model=e1000")
    done
    sudo qemu-img create -f qcow2 -F qcow2 -b "$IMG/col334-base.qcow2" "$IMG/col334-$name.qcow2"
    virt-install --connect qemu:///system --name "col334-$name" --memory "$mem" --vcpus 1 \
        --disk "$IMG/col334-$name.qcow2" --import --osinfo ubuntu22.04 "${nets[@]}" \
        --graphics none --noautoconsole
}
make_vm client 768 lanA linkD
make_vm r1     512 lanA lanB
make_vm r2     512 lanB lanC linkD
make_vm server 768 lanC
for vm in client r1 r2 server; do
    echo "== col334-$vm"
    virsh -c qemu:///system domiflist "col334-$vm"
done
