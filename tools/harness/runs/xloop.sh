# Runs /Users/tester/xloop.sh as the user (whatever a measurement or a test program needs); its output in
# /Volumes/SystemRoot/root/shots/xloop.txt, ending with "done".
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 15
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O
(echo start; /bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /usr/bin/env DEVELOPER_DIR=$DEVELOPER_DIR /bin/bash /Users/tester/xloop.sh; echo done) > $O/xloop.txt 2>&1
echo RUN-DONE
