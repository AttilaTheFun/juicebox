# A clean build of Visor's iOS app with Bazel (the checkout and Bazel are put in place by setup.sh); the result in
# /Volumes/SystemRoot/root/shots/build.txt, Bazel's output in /Users/tester/visor-build.log.
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
sleep 60
O=/Volumes/SystemRoot/root/shots; /bin/mkdir -p $O
cat > /Users/tester/visor-rebuild.sh <<'INNER'
#!/bin/bash
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer PATH=/usr/local/bin:/usr/bin:/bin:/usr/sbin:/sbin
cd /Users/tester/visor
/usr/local/bin/bazel clean > /dev/null 2>&1
a=$(date +%s)
# (no cache: neither the lease's disk cache of the image's bazelrc nor Nimbus' shared one; the build is the test)
VISOR_CI_PACKAGE=.ci/proof-apps tools/ci/container_build.sh --config=drive --ios_multi_cpus=sim_arm64 --disk_cache= --remote_cache= //applications/visor_ios > /Users/tester/visor-build.log 2>&1
echo "app build (after bazel clean): exit $? in $(( $(date +%s) - a )) s"
INNER
/bin/chmod +x /Users/tester/visor-rebuild.sh
/bin/launchctl asuser 501 /usr/bin/sudo -u tester -H /Users/tester/visor-rebuild.sh > $O/build.txt 2>&1
echo RUN-DONE
