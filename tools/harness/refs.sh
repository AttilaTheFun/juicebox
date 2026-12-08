#!/bin/bash
# On a Nimbus Mac VM (xcode_27_2): the reference screens compare.py measures the container's against, taken the way
# runs/screens.sh takes the container's, and sent to the container's forwarded port (lease it with ports: [9099]):
#   refs.sh <host:port as the lease printed it, reached from the VM as 192.168.64.1:<port>>
# In the container first: mkdir -p /root/ref && cd /root/ref && python3 -c 'import socket,subprocess; ...' (setup.sh
# has `receive`), or `bash setup.sh receive /root/ref`.
PORT=${1:?usage: refs.sh <forwarded port>}
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
S="xcrun simctl"; O=$(mktemp -d) # (bash: zsh would not split "$S")
$S boot "iPhone 17" 2>/dev/null; $S bootstatus "iPhone 17" > /dev/null
$S status_bar booted override --time 9:41 --dataNetwork wifi --wifiMode active --wifiBars 3 --cellularMode active --cellularBars 4 --operatorName "" --batteryState charged --batteryLevel 100
sleep 60
$S io booted screenshot $O/home.png > /dev/null 2>&1
$S launch booted com.apple.Preferences > /dev/null; sleep 45; $S io booted screenshot $O/settings.png > /dev/null 2>&1
$S launch booted com.apple.mobilesafari > /dev/null; sleep 75; $S io booted screenshot $O/safari.png > /dev/null 2>&1
$S terminate booted com.apple.mobilesafari; $S terminate booted com.apple.Preferences
ls -la $O
(cd $O && COPYFILE_DISABLE=1 tar -cf - home.png settings.png safari.png | nc 192.168.64.1 $PORT) # (without macOS's ._ files)
