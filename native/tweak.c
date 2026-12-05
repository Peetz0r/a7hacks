/* libtweak.so - the root exec call from OpenMemories-Tweak (github.com/ma1co/OpenMemories-Tweak, MIT), and
 * nothing else: the app only uses Shell.exec(). It runs a shell command as root, outside the Android chroot.
 *
 * The work is done by shell_exec_async() in openmemories-platform/api/shell.c (the OpenMemories-Platform
 * submodule, MIT, (c) 2017 ma1co): it sends the command to Sony's boot-in message queue through
 * libosal_uipc.so, which is on the camera. At most 255 characters, and there's no answer.
 *
 * This is Tweak's jni.cpp nativeExec in C, with the same class and method names: Shell.java and
 * NativeException.java live in Tweak's package so these names still match.
 */
#include <jni.h>
#include "api/shell.h"

JNIEXPORT void JNICALL Java_com_github_ma1co_openmemories_tweak_Shell_nativeExec(JNIEnv *env, jclass clazz,
                                                                                 jstring command)
{
    const char *cmd = (*env)->GetStringUTFChars(env, command, NULL);
    if (!cmd)
        return; // OutOfMemoryError is already pending
    int err = shell_exec_async(cmd);
    (*env)->ReleaseStringUTFChars(env, command, cmd);
    if (err)
        (*env)->ThrowNew(env, (*env)->FindClass(env, "com/github/ma1co/openmemories/tweak/NativeException"),
                         "shell_exec_async failed");
}
