# Setting Up the Four VMs: Exact Steps

Follow these in order. Commands in **"HOST"** blocks run in a normal terminal on your
laptop. Commands in **"VM"** blocks run inside a VM's console. Total time: about 1–1.5 hours,
mostly waiting for downloads.

## Why KVM and not VirtualBox
VirtualBox 7.0.26 is installed on your laptop, but its kernel module (`vboxdrv`) isn't
built for your kernel (7.0.0-34): `VBoxManage` prints *"The vboxdrv kernel module is not
loaded"*, and no VM can start. VirtualBox 7.0 doesn't support kernels that new.

**KVM** is the hypervisor built into Linux itself. It already works on your laptop
(`/dev/kvm` exists, and `virt-manager`, `virsh`, `virt-install` are installed, you're in
the `libvirt` group). The assignment allows *"any hypervisor that supports isolated
internal networks"* (§1.5), and libvirt's isolated networks are exactly that. Write
one sentence about this in the report.

**Words used below.**
- **libvirt**: the service that manages KVM VMs.
- **`virsh`**: its command-line tool. `-c qemu:///system` means "the system-wide VMs".
- **`virt-install`**: creates a VM.
- **`virt-manager`**: the graphical tool (like the VirtualBox window).
- **cloud image**: a ready-installed Ubuntu disk, configured on first boot by **cloud-init**,
  so there's no installer to click through.

## Plan
```
1. free resources            4. build the base VM (packages + code)   7. Part A (R1-R3)
2. create 4 isolated nets    5. turn off auto-networking, shut down   8. Parts C/D/E (R4, R5)
3. download Ubuntu 22.04     6. clone it into client, r1, r2, server  9. capture (R6)
```
Space: VM disks go in `/var/lib/libvirt/images` on your `/` partition (27 GB free).
`/home` is 97% full, so don't put them there. The four clones share the base disk and
each only stores its own changes, so the whole thing needs roughly 4–5 GB.

---

## Step 1: Free memory
You have ~15 GB of RAM but only ~2 GB free (the browser uses ~5 GB). The base VM needs
1.5 GB while it's being built, and the four final VMs need ~2.5 GB together. **Close
most browser tabs**, then check:
```
HOST$ free -h          # "available" should be at least 3 GB
```
Docker is running on your laptop. Docker can make the host firewall drop traffic between
VMs on Linux bridges. Stopping it during this work avoids the problem:
```
HOST$ sudo systemctl stop docker docker.socket
```

## Step 2: Create the four internal networks
```
HOST$ cd ~/Documents/GitHub/COL334_ass_3
HOST$ bash vm/networks.sh
```
Expected at the end:
```
 Name      State    Autostart   Persistent
 default   active   yes         yes      ← libvirt's NAT network (Internet), only for installing
 lanA      active   yes         yes
 lanB      active   yes         yes
 lanC      active   yes         yes
 linkD     active   yes         yes
```
What it does: each network is a virtual switch (a Linux bridge `br-lanA`, …) with **no
address for the host, no DHCP, and no route out**: isolated (read `vm/networks.sh`).
Check that the host isn't on them:
```
HOST$ ip -br addr show br-lanA        # expect no address after "UP"/"DOWN"
```

## Step 3: Download Ubuntu 22.04 (cloud image, ~650 MB)
```
HOST$ sudo wget -O /var/lib/libvirt/images/jammy-cloudimg.img \
      https://cloud-images.ubuntu.com/releases/22.04/release/ubuntu-22.04-server-cloudimg-amd64.img
HOST$ sudo qemu-img create -f qcow2 -F qcow2 \
      -b /var/lib/libvirt/images/jammy-cloudimg.img /var/lib/libvirt/images/col334-base.qcow2 10G
```
`qemu-img create … -b` makes a new 10 GB disk that starts as a copy of the cloud image but
only stores changes (**copy-on-write**). The original image is never modified.

## Step 4: Build the base VM
### 4.1 Start it (with Internet through libvirt's `default` NAT network)
```
HOST$ virt-install --connect qemu:///system --name col334-base --memory 1536 --vcpus 2 \
      --disk /var/lib/libvirt/images/col334-base.qcow2 --import --osinfo ubuntu22.04 \
      --network network=default,model=virtio \
      --cloud-init user-data=$HOME/Documents/GitHub/COL334_ass_3/vm/user-data \
      --graphics none
```
Your terminal becomes the VM's console (`--graphics none` = text console). Boot messages
scroll by. cloud-init then installs g++, make, iptables, tcpdump, traceroute, curl,
wget and python3 (see `vm/user-data`), which takes a few minutes. When `login:` appears, log in:
**user `ubuntu`, password `col334`**. Then wait for cloud-init to finish:
```
VM$ cloud-init status --wait       # wait for "status: done"
VM$ g++ --version | head -1        # g++ (Ubuntu 11.x ...) — the graders' compiler version
```
(To leave a VM console at any time press **Ctrl+]**. To get back in:
`virsh -c qemu:///system console col334-base`, then press Enter.)

### 4.2 Copy the code into the VM
In a **second host terminal**, pack the code and serve it to the VM. libvirt's NAT
network gives the host the address 192.168.122.1, which the VM can reach:
```
HOST$ cd ~/Documents/GitHub/COL334_ass_3
HOST$ mkdir -p /tmp/col334-share
HOST$ tar czf /tmp/col334-share/code.tar.gz --exclude=./bin --exclude=./.git --exclude=./COL334_assignment_3.pdf .
HOST$ sudo ufw allow in on virbr0 to any port 8000 proto tcp     # let the VM through your firewall
HOST$ python3 -m http.server 8000 --bind 192.168.122.1 --directory /tmp/col334-share
```
In the VM:
```
VM$ mkdir -p ~/COL334_ass_3 && cd ~/COL334_ass_3
VM$ curl -O http://192.168.122.1:8000/code.tar.gz && tar xzf code.tar.gz && rm code.tar.gz
VM$ make                      # must finish with no errors under g++ 11
VM$ ls bin                    # http_client  http_server
```
Then stop the host's `http.server` with Ctrl+C. Keep the ufw rule until Step 6 in case you
need to copy again, then remove it (Step 6.4).

### 4.3 Turn off automatic networking, set rp_filter (§1.5)
The assignment says each machine starts with **interfaces down, no addresses** (only your
scripts configure them), **no DHCP**, and **rp_filter = 1** on every interface.
```
VM$ sudo tee /etc/sysctl.d/99-col334.conf <<'EOF'
net.ipv4.conf.all.rp_filter = 1
net.ipv4.conf.default.rp_filter = 1
net.ipv4.conf.*.rp_filter = 1
EOF
VM$ sudo mkdir -p /root/netplan-backup && sudo mv /etc/netplan/*.yaml /root/netplan-backup/
VM$ echo 'network: {config: disabled}' | sudo tee /etc/cloud/cloud.cfg.d/99-disable-network-config.cfg
VM$ sudo touch /etc/cloud/cloud-init.disabled
VM$ sudo systemctl mask systemd-networkd-wait-online.service
VM$ sudo poweroff
```
What each line does:
1. **sysctl file:** sets `rp_filter` to 1 (strict) at every boot, overriding Ubuntu's default
   of 2. The `*` line also covers each interface by name.
2. **netplan:** Ubuntu's network configuration (it would turn DHCP on). Moving the file away
   means no interface is configured at boot.
3. **cloud-init config + disabled flag:** stop cloud-init from writing a new network config,
   or re-running in the clones.
4. **masking `wait-online`:** stops a 2-minute boot delay while Ubuntu "waits for network"
   that will never come.
5. **poweroff:** the base VM must be **off**, and must **stay off** from now on, because the
   clones are built on top of its disk.

## Step 5: Create client, r1, r2 and server
```
HOST$ bash vm/create_vms.sh
```
This creates four copy-on-write disks on top of the base disk and four VMs, each attached
**only** to its internal networks. No NAT, so no Internet and no host connection (§1.5).
At the end it prints each VM's network cards, for example:
```
== col334-client
 Interface   Type      Source   Model    MAC
 vnet3       network   lanA     e1000    52:54:00:aa:bb:01
 vnet4       network   linkD    e1000    52:54:00:aa:bb:02
```
**Why e1000 and not virtio** (the faster "paravirtual" card): with virtio, the kernel on
one VM leaves the TCP checksum unfinished (`cksum 0x1846 (incorrect …)` in tcpdump),
expecting the other side to trust it. Our TCP must drop packets with wrong checksums (T4),
so connections time out. That really happened on the first try. The emulated Intel e1000,
like VirtualBox's card, computes real checksums.

**Keep this output.** You'll use the MAC addresses to work out which interface inside the
VM is which network. Also take a **screenshot for report R1**, either of this output or of
`virt-manager` (open the VM → light-bulb "Show virtual hardware details" → each NIC shows
"Network source: Virtual network 'lanA'").

## Step 6: First login to each VM
Open **four host terminal tabs**, one per VM:
```
HOST$ virsh -c qemu:///system console col334-client     # then press Enter; log in ubuntu / col334
HOST$ virsh -c qemu:///system console col334-r1
HOST$ virsh -c qemu:///system console col334-r2
HOST$ virsh -c qemu:///system console col334-server
```
### 6.1 Name each machine (so screenshots show which VM is which)
In each VM, with its own name (client / r1 / r2 / server):
```
VM$ sudo hostnamectl set-hostname client && echo '127.0.1.1 client' | sudo tee -a /etc/hosts
VM$ exit                  # log in again: the prompt is now ubuntu@client
```
### 6.2 Find the interface names
```
VM$ ip -br link
lo       UNKNOWN 00:00:00:00:00:00 ...
enp1s0   DOWN    52:54:00:aa:bb:01 ...     ← MAC ...:01 = lanA  (from Step 5's table)
enp2s0   DOWN    52:54:00:aa:bb:02 ...     ← MAC ...:02 = linkD
```
Match each MAC with Step 5's table. With KVM the names are usually `enp1s0`, `enp2s0` and
`enp3s0`, in the same order the networks were listed. **Always check the MACs; don't assume.**
### 6.3 Check the starting state (§1.5)
```
VM$ ip -br addr                    # every interface DOWN, no 10.10.x.x addresses
VM$ sysctl -a 2>/dev/null | grep '\.rp_filter'   # every line "= 1"
```
If any rp_filter line isn't 1, set them all (needed after every boot, before the scripts):
```
VM$ for f in /proc/sys/net/ipv4/conf/*/rp_filter; do echo 1 | sudo tee $f >/dev/null; done
```
### 6.4 Remove the temporary firewall rule on the host
```
HOST$ sudo ufw delete allow in on virbr0 to any port 8000 proto tcp
```

## Step 7: Part A, the network (report R1, R2, R3)
Use the interface names you found in 6.2 (examples assume `enp1s0`, `enp2s0`, `enp3s0` in
network order):
```
client$ cd ~/COL334_ass_3 && sudo ./netcfg/client.sh enp1s0 enp2s0          # IF_A IF_D
r1$     cd ~/COL334_ass_3 && sudo ./netcfg/r1.sh enp1s0 enp2s0              # IF_A IF_B
r2$     cd ~/COL334_ass_3 && sudo ./netcfg/r2.sh enp1s0 enp2s0 enp3s0       # IF_B IF_C IF_D
server$ cd ~/COL334_ass_3 && sudo ./netcfg/server.sh enp1s0                 # IF_C
```
Checks and screenshots (type `clear` first so each screenshot shows the command):
```
each VM$  ip -br addr ; ip route                                    # R1
each VM$  sysctl -a 2>/dev/null | grep '\.rp_filter'                # R3
client$   ping -c 2 10.10.3.10 ; ping -c 2 10.10.4.1                # quick reachability
client$   traceroute -n 10.10.3.10      # R2: expect 10.10.1.1, 10.10.4.1, 10.10.3.10
server$   traceroute -n 10.10.1.10      # R2: expect 10.10.3.1, 10.10.1.10
```
If the results differ from `03_partA_implementation.md`, stop and check the interface
mapping (6.2). A swapped pair of interfaces is the most common mistake.
**Screenshots** are easiest with your desktop's screenshot tool (PrtSc) on the terminal tab.
The report needs readable text with the command visible.

## Step 8: Parts C, D, E (report R4, R5)
Tip: `virsh console` allows only one session per VM. To run a server and still type
commands on the same VM, start the server in the **background** with `&` (as below), with
its output sent to a file so it doesn't clutter the console. `jobs` lists background jobs,
and `kill %1` stops job 1 (only for jobs started without `sudo`).

### 8.1 Test files on the server
```
server$ mkdir -p ~/www && cd ~/www
server$ echo '<html><body><h1>COL334 test page</h1></body></html>' > index.html
server$ head -c 500000 /dev/urandom > big.bin                  # ≥100 KB binary (R4)
server$ md5sum index.html big.bin                               # note these for R4/R5
```
### 8.2 R4: our client vs a standard server
```
server$ cd ~/www && python3 -m http.server 8000 >/dev/null 2>&1 &
client$ cd ~
client$ sudo ~/COL334_ass_3/client/run-client http://10.10.3.10:8000/index.html -o page.html; echo "exit=$?"
client$ sudo ~/COL334_ass_3/client/run-client http://10.10.3.10:8000/big.bin -o big.bin; echo "exit=$?"
client$ curl -s -o page_curl.html http://10.10.3.10:8000/index.html
client$ curl -s -o big_curl.bin http://10.10.3.10:8000/big.bin
client$ md5sum page.html page_curl.html big.bin big_curl.bin    # pairs must match (and match the server's)
server$ kill %1                                                  # stop python's server
```
### 8.3 R5 / Part E: curl, wget and our client vs our server
```
server$ sudo ~/COL334_ass_3/server/run-server -p 8080 -d ~/www --log ~/server.log 2>~/server.err &
server$ cat ~/server.err                                         # one line per request served
client$ curl -s -o f_curl.bin http://10.10.3.10:8080/big.bin
client$ wget -q -O f_wget.bin http://10.10.3.10:8080/big.bin
client$ sudo ~/COL334_ass_3/client/run-client http://10.10.3.10:8080/big.bin -o f_ours.bin; echo "exit=$?"
client$ md5sum f_curl.bin f_wget.bin f_ours.bin                  # all equal to the server's big.bin
```
Leave our server running for Step 9.

## Step 9: R6, a capture of one complete connection of our client
```
client$ sudo tcpdump -nn -i any -w conn.pcap 'tcp port 8080' 2>/dev/null &
client$ sleep 1                            # give tcpdump a moment to start
client$ sudo ~/COL334_ass_3/client/run-client http://10.10.3.10:8080/index.html -o x.html --log client.log; echo "exit=$?"
client$ sudo pkill tcpdump                 # stop tcpdump
client$ tcpdump -nn -r conn.pcap           # screenshot this
client$ cat client.log                     # our own packet log, for comparison
```
`-i any` captures on all interfaces. That's needed because requests leave on LAN A and
replies arrive on Link D (asymmetric routing from Part A).

Optional, for the R6 description (retransmissions, out-of-order handling, congestion
control): add loss and reordering on r2's Link D interface, repeat the download of `big.bin`
with `--log`, then remove it:
```
r2$ sudo tc qdisc add dev enp3s0 root netem delay 5ms loss 5% reorder 25% 50%   # enp3s0 = r2's IF_D
client$ sudo ~/COL334_ass_3/client/run-client http://10.10.3.10:8080/big.bin -o b2.bin --log loss.log; echo "exit=$?"
server$ awk '$1=="SEND" && $(NF-1)!="len=0" {print $7}' ~/server.log | sort | uniq -d | wc -l   # how many segments were resent
r2$ sudo tc qdisc del dev enp3s0 root
```
In `loss.log`, look for runs of identical `ack=` values followed by a big jump (out-of-order
data being buffered, then the hole filled). In `server.log`, look for a `SEND` whose `seq`
was already sent (a retransmission). `04_partB_tcp.md` O6 explains a real example.

---

## After a reboot of the VMs
The configuration doesn't survive a reboot (that's allowed). Repeat 6.3 (check
rp_filter) and Step 7, and add the RST rule again by hand. Since the Piazza clarification,
our launchers no longer do this ("never call iptables from your code"; the grader installs
the same rule itself):
```
client$ sudo iptables -I OUTPUT -p tcp --sport 61000:65535 --tcp-flags RST RST -j DROP
server$ sudo iptables -I OUTPUT -p tcp --sport 8080:8083 --tcp-flags RST RST -j DROP
```
Without it our client times out right after the SYN-ACK (the kernel resets the connection).

## Updating the code inside the VMs later (only if the code changes)
Only client and server need it (routers only use `netcfg/`). For one VM, e.g. client:
```
HOST$ virsh -c qemu:///system attach-interface col334-client network default --model virtio --live
HOST$ (pack and serve the code as in 4.2, including the ufw rule)
client$ ip -br link                              # the new DOWN interface, e.g. enp7s0
client$ sudo ip addr add 192.168.122.50/24 dev enp7s0 && sudo ip link set enp7s0 up
client$ cd ~/COL334_ass_3 && curl -O http://192.168.122.1:8000/code.tar.gz && tar xzf code.tar.gz && make
client$ sudo ip link set enp7s0 down
HOST$ virsh -c qemu:///system domiflist col334-client        # note the MAC of the "default" one
HOST$ virsh -c qemu:///system detach-interface col334-client network --mac <that MAC> --live
```
(Static address .50, so no DHCP needed. Use .51 for the server.)

## Troubleshooting
| Problem | Fix |
|---|---|
| `virt-install`: permission denied on the disk | the disk must be in `/var/lib/libvirt/images` (created with `sudo`) |
| console shows nothing | press Enter; if still nothing, wait. The first boot takes a minute |
| `cloud-init status` says error | `sudo cat /var/log/cloud-init-output.log`; usually a failed download: check `ping -c1 8.8.8.8` in the base VM |
| `curl` to 192.168.122.1 hangs | the ufw rule from 4.2 is missing, or `http.server` isn't running on the host |
| VMs on the same network can't ping each other | interface mapping wrong (6.2), or Docker's bridge filtering: `lsmod \| grep br_netfilter`; if loaded: `sudo sysctl -w net.bridge.bridge-nf-call-iptables=0` |
| interfaces are UP with addresses at boot | a netplan file is still in `/etc/netplan` (Step 4.3) |
| very low RAM | close the browser; VMs need ~2.5 GB together |
| want to start over | `virsh -c qemu:///system destroy col334-client; virsh -c qemu:///system undefine col334-client --remove-all-storage` (same for others), then Step 5 again |

## Cleaning up after the assignment
```
HOST$ for vm in client r1 r2 server base; do
        virsh -c qemu:///system destroy col334-$vm 2>/dev/null
        virsh -c qemu:///system undefine col334-$vm --remove-all-storage
      done
HOST$ for n in lanA lanB lanC linkD; do
        virsh -c qemu:///system net-destroy $n; virsh -c qemu:///system net-undefine $n
      done
HOST$ sudo rm /var/lib/libvirt/images/jammy-cloudimg.img
HOST$ sudo systemctl start docker
```
