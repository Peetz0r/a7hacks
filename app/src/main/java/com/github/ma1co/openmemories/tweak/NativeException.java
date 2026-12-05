package com.github.ma1co.openmemories.tweak;

// Must live in this package: libtweak.so (native/tweak.c, from OpenMemories-Tweak) looks it up by name.
public class NativeException extends Exception {
    public NativeException(String message) {
        super(message);
    }
}
