/* Dropbear options for α7-hacks (copied into Dropbear's build directory by build.sh). The server runs as root
 * in its own mount namespace with a RAM /etc that the helper writes (passwd, authorized_keys); keys only. */

/* the app's lib directory: Android installs only lib*.so files from the APK, so that's what they're called */
#define SFTPSERVER_PATH "/android/data/lib/nl.peetz0r.a7hacks/lib/libsftpserver.so"
#define DROPBEAR_PATH_SSH_PROGRAM "/bin/false"

/* the only host key: ed25519, on flash so it survives a cold boot (the helper passes it with -r, -R makes it) */
#define ED25519_PRIV_FILENAME "/android/data/ssh/dropbear_ed25519_host_key"
#define DROPBEAR_PIDFILE "/android/dev/a7hacks.sshd.pid"

#define DROPBEAR_SVR_PASSWORD_AUTH 0
#define DROPBEAR_SVR_AGENTFWD 0
#define DROPBEAR_X11FWD 0

#define DEFAULT_ROOT_PATH "/sbin:/usr/sbin:/bin:/usr/bin"   /* Android's programs only run in its chroot */
