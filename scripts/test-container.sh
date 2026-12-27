#!/usr/bin/env bash
set -euo pipefail
cd /work
cmake -S . -B build-tests -DCMAKE_BUILD_TYPE=Debug -DBUILD_HOST_SSH=ON
cmake --build build-tests -j2
ctest --test-dir build-tests -R '^profile$' --output-on-failure
ctest --test-dir build-tests -R '^profile-sd$' --output-on-failure
ctest --test-dir build-tests -R '^terminal$' --output-on-failure
ctest --test-dir build-tests -R '^terminal-security$' --output-on-failure
ctest --test-dir build-tests -R '^ui-model$' --output-on-failure
build-tests/ssh-thread-test cancel /tmp
fixture=$(mktemp -d)
trap 'kill "${sshd_pid:-}" "${proxy_pid:-}" 2>/dev/null || true; rm -rf "$fixture"' EXIT
mkdir -p /run/sshd "$fixture/keys"
id tester >/dev/null 2>&1 || useradd -m -s /bin/bash tester
echo 'tester:test-password' | chpasswd
ssh-keygen -q -t rsa -b 2048 -m PEM -N '' -f "$fixture/keys/id_rsa"
ssh-keygen -q -t rsa -b 2048 -m PEM -N key-passphrase -f "$fixture/keys/id_rsa_encrypted"
ssh-keygen -q -t rsa -b 2048 -N '' -f "$fixture/keys/id_rsa_openssh"
ssh-keygen -q -t ed25519 -N '' -f "$fixture/keys/id_ed25519"
ssh-keygen -q -t ed25519 -N key-passphrase -f "$fixture/keys/id_ed25519_encrypted"
rm -rf /home/tester/switch-shell-test
mkdir -p /home/tester/switch-shell-test
chown tester:tester /home/tester/switch-shell-test
ln -s missing-target /home/tester/switch-shell-test/broken-link
ln -s . /home/tester/switch-shell-test/self-link
cat "$fixture"/keys/*.pub > "$fixture/authorized_keys"
chmod 755 "$fixture"
cat > "$fixture/sshd_config" <<EOF
LogLevel VERBOSE
Subsystem sftp internal-sftp
Port 2222
ListenAddress 127.0.0.1
HostKey /etc/ssh/ssh_host_rsa_key
PidFile $fixture/sshd.pid
AuthorizedKeysFile $fixture/authorized_keys
StrictModes no
PasswordAuthentication yes
KbdInteractiveAuthentication no
UsePAM no
PermitRootLogin no
AllowUsers tester
EOF
/usr/sbin/sshd -D -e -f "$fixture/sshd_config" > "$fixture/sshd.log" 2>&1 &
sshd_pid=$!
python3 tests/http_proxy.py &
proxy_pid=$!
sleep 1
for case in password known key encrypted key-openssh ed25519 ed25519-encrypted transfer proxy proxy-auth auth-failure proxy-failure cancel; do
    build-tests/ssh-test "$case" "$fixture" || { tail -80 "$fixture/sshd.log"; exit 1; }
done
build-tests/files-test "$fixture"
rm "$fixture/known_hosts"
build-tests/ssh-test reject "$fixture"
test ! -f "$fixture/known_hosts"
printf '[127.0.0.1]:2222 ' > "$fixture/known_hosts"
cat "$fixture/keys/id_rsa.pub" >> "$fixture/known_hosts"
build-tests/ssh-test mismatch "$fixture"
! grep -qF "$(awk '{print $2}' "$fixture/keys/id_rsa.pub")" "$fixture/known_hosts"
build-tests/ssh-test known "$fixture"
printf '[127.0.0.1]:2222 ' > "$fixture/known_hosts"
cat "$fixture/keys/id_rsa.pub" >> "$fixture/known_hosts"
cp "$fixture/known_hosts" "$fixture/known_hosts.before"
build-tests/ssh-test mismatch-reject "$fixture"
cmp "$fixture/known_hosts.before" "$fixture/known_hosts"
