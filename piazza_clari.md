
Anonymous Atom  6 days ago
VirtualBox from apt doesn't build on my Linux kernel (7.0, the KVM modpost error). Can I use QEMU/KVM with four isolated internal networks instead of VirtualBox? Same four Ubuntu VMs, same addresses and routes, no DHCP and no host access after setup. Thanks.
1
Pratikkumar Bulani  6 days ago
Sure, you can use QEMU/KVM
1
Anonymous Calc  6 days ago
on UTM (Apple Silicon, QEMU backend) there are no named internal networks, so I’m wiring each of the four links as a point-to-point QEMU socket netdev on loopback (-netdev socket,udp=...,localaddr=... ). It’s isolated, with no DHCP and no host adapter. Is that acceptable? And for R1, is a screenshot of UTM’s QEMU Arguments pane showing the netdev lines enough in place of an adapter-settings dialog?

0
Pratikkumar Bulani  5 days ago
Yes, this point-to-point UDP socket-netdev wiring is acceptable, provided that you have reproduced the 4 isolated internal networks exactly (each VM should carry its own link interface).

For R1, a screenshot of UTM's QEMU Arguments pane showing each VM's -netdev/-device lines is an acceptable substitute for an adapter-settings dialog, provided shows all of that VM's links and is accompanied by '''ip -br addr''' and '''ip route''' run inside each VM.

Note that the autograder is hypervisor-agnostic (it recreates the topology in namespaces) and grades the netcfg scripts, the programs, the logs and the captures. So, this choice affects only your report and maybe viva (depending on the TA).

1

Resolved
Anonymous Calc  6 days ago
Kernel RSTs: A raw socket gets no kernel TCP socket on its port, so the kernel will answer an incoming SYN or SYN-ACK with its own RST. Is an  iptables rule that drops outgoing RSTs allowed? If so, is it set up manually outside our code, given that exec and system() are banned? Or does the grading setup already handle it?

T14 fairness: Under what conditions is it run: bottleneck bandwidth, RTT and buffer size, and on which link? What counts as “roughly equal” (a numeric ratio)? curl uses CUBIC, so is Reno-style control enough? Also, the server handles one connection at a time, so how are “several connections of each kind at once” run? Is it several server instances on different ports?

Source address: The client has two addresses (10.10.1.10 and 10.10.4.2). Should it always use 10.10.1.10 as the source? The server’s replies return via r2 and Link D, so confirm that arriving on the Link D interface is intended.

1
Pratikkumar Bulani  5 days ago
1)
Yes, the kernel RSTs are a known raw-socket artifact, and you may configure an iptables OUTPUT DROP for kernel RSTs manually on your VMs. Do not put it in netcfg/*.sh and never call iptables from your code.
In the autograder you don't need it at all: the grading namespaces already install exactly this rule (client ports 61000-65535, server ports 8080-8083).

2)
After going through the autograder script, I have found the following conditions kept as bottleneck to check the fairness:
Fairness runs over a 10 Mbit/s, 10 ms delay, 30-packet-queue bottleneck on Link D (r2→client), plus 10 ms delay on r1→r2.
"Several connections of each kind" is done by running several instances of your server on consecutive ports (8080, 8081, …), each with its own client, against several concurrent curls — your server stays single-connection per process, as Part D requires.

3)
You have a valid question which raised a confusion for me as well. Let me confirm this from the assignment owner (Salil) and get back to you by tonight.
0
Pratikkumar Bulani  5 days ago
3)
Use 10.10.1.10 as source for everything routed via r1; 10.10.4.2 only for Link-D-local peers. A source of 10.10.4.2 toward the server would be dropped by r1's strict rp_filter. 
And yes: server --> client packets arriving on your Link D interface, addressed to 10.10.1.10, are exactly the intended asymmetric path.
1

Resolved
Arin Nitin Chandurkar  5 days ago
I have added one more additional adapter per VM for SSH [VirtualBox's terminal is difficult to use], so if I have that in my screenshots, is that fine?
0
Shailesh Dagar  5 days ago
Yes, that is fine.
0

Resolved
Anonymous Poet  5 days ago
Can i use ubuntu 22.04 server version, my laptop can't the GUI of desktop version
0
Pratikkumar Bulani  5 days ago
Sure, shouldn't be an issue if you use Ubuntu 22.04 server VMs
1

Resolved
Abhishek Jain  4 days ago
can i hardcode source ip address in run-server and run-client scripts?
0
Pratikkumar Bulani  3 days ago
Technically, this would still pass the autograder, but is not the correct way to do so.
The correct way is to query the kernel routing table.
0

Resolved
Anonymous Beaker  2 days ago
Can you please explain this line in Part A 1.3 A7 “All machines start with strict reverse-path filtering (rp_filter = 1)” ?

0
Pratikkumar Bulani  2 days ago
Please refer to my comment in @25_f7
0

Resolved
Pratikkumar Bulani  2 days ago
The 4 VMs over which the autograder will run starts with strict reverse-path filtering (rp_filter=1).

It is your duty to relax this strict reverse-path filtering in the netcfg scripts. But do not relax this on all the 4 VMs.

0
Anonymous Beaker  2 days ago
The default rp_filter setting is loose on ubuntu, so will the autograder set all the interfaces to strict before running our shell scripts (although 1.4 says that scripts would be run on freshly booted machines)? Also are there any other changes in default settings which the autograder will make (and so we should explicity set them in the script even if they are default after boot) ?

0
Pratikkumar Bulani  2 days ago
The grader, before it runs your netcfg scripts, sets rp_filter=1 on all and every interface of every machine. Ubuntu's boot default is not the state you are evaluated from.
So write your netcfg scripts assuming strict rp_filter everywhere at start: relax it only where the asymmetric paths force you to (client and r2), and make sure it ends strict on r1 and the server.

For any other changes in the VM default settings, either I will have to go through the autograder codebase in detail or let me confirm this from the assignment owner (Salil) and get back to you by tomorrow.
0
Pratikkumar Bulani  2 days ago
Other settings the grader changes:

before Part A, only rp_filter. 

For Parts B-E the grader also (a) disables NIC offloads on every internal interface (b) installs the iptables OUTPUT rules that drop the kernel's RSTs

1

Resolved
Anonymous Scale  2 days ago
a. Are we allowed to use IPPROTO_TCP with IP_HDRINCL set for the socket or does it need to be IPPROTO_RAW with an alternative socket for receiving meessages?

b. Are we allowed to use poll to receive messages? Or is there a different method we're supposed to follow to check the buffer?
0
Pratikkumar Bulani  2 days ago
a)
Both are allowed. The rule is only that every TCP packet you send/receive goes through a raw IP socket and that the IPv4 header on the wire is the one you built. Concretely, the checks accept either a raw socket created with IPPROTO_RAW, or a raw socket (e.g. SOCK_RAW/IPPROTO_TCP) on which you set IP_HDRINCL to a non-zero value.

b) 
Yes, poll is fine. poll/select/epoll, or a blocking recv, all satisfy the specifications.

0

Resolved
Anonymous Mouse  2 days ago
can we identify the local ip address by connecting a dummy udp socket to the destination instead of quering the routing table
0
Pratikkumar Bulani  2 days ago
Yes - this "dummy UDP socket" trick is exactly how you ask the kernel's routing table without sending anything
0
Anonymous Gear  22 hours ago
i hope not doing this and just knowing this will also be fine since its just few extra lines of code, and for assignment we know what path client -> server packet takes so we can just use that information right?
0
Pratikkumar Bulani  21 hours ago
Your doubt is not clear to me. Please explain in detail.
0
Anonymous Gear  19 hours ago
i was asking that if hard coding the client source ip also fine for this assignment?
as other than that there is no need to know local ip.
0
Pratikkumar Bulani  11 hours ago
Is your question different from the discussion @25_f5? If yes, please just point out the difference.

I am currently viewing your doubt same as the above mentioned discussion. 

0
Pratikkumar Bulani  11 hours ago
The answer which I gave in @25_f5 will remain the same in your case as well. 

Irrespective of the script in which you have hardcoded the client's IP address, you would pass the autograder, but it is not the correct way to do so.

1

Resolved
Anonymous Gear  1 day ago
In congestion control what should we follow, during exponential growth phase if cwnd < ssthresh then every ack should increase it by 1mss but if adding makes it exceed the ssthresh should we cap it or not?
also on duplicate ack (triple) we do ssthresh = cwnd/2 but for cwnd do we just set it to ssthresh or cwnd = ssthrest + 3mss because in different editions of books its done differently and also differs in slides.
or it doesnt matter we can do anything as long as its correct?
0
Pratikkumar Bulani  1 day ago
Yes - it does not matter as long as it is correct.
Choose one coherent variant, implement it everywhere, and state exactly which one in the R6 design note report.
The viva (depending on the TA) might ask you to explain what you implemented.
0

Resolved
Anonymous Helix  1 day ago
Our raw-socket receiver verifies checksums (T4), but with GRO enabled the kernel merges segments before the raw socket sees them, so checksums fail. May the launchers run ethtool -K <if> gro off, or is GRO already off in the grading namespaces?
0
Pratikkumar Bulani  1 day ago
Yes - the grader disables NIC offloads (for parts B-E) by running this mentioned ethtool command in which the GRO is turned off in the namespaces.
I have mentioned additional settings applied by the grader in my comment @25_f7
0

Resolved
Anonymous Comp  1 day ago
How much tolerance will be allowed in fairness? Is around 10% fine?
0
Anonymous Comp  1 day ago
Basically if I am running a 2 client 2 server system [2 curls and 2 ./run-client] 
Will the fairness be judge by the auto-grader based on the nearness of the time required to fetch the said file from the HTTP server? 

Like (max_time - min_time), for e.g.

0
Pratikkumar Bulani  23 hours ago
A deviation of around 10% from an equal split is comfortably fine, in both the 1‑vs‑1 and the multi‑flow case.

What fails is a flow that systematically grabs much more than its equal share, backs off so much that it gets much less, or starves one of the other flows.

0
Compose a new followup discussion
