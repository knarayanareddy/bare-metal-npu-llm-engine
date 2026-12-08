/* Minimal jni.h stub for HOST SYNTAX CHECKS ONLY (android/tests/s23_jni_syntax_test.sh).
 * Covers exactly the JNI surface s23_jni.cpp uses. Never link this into a real app --
 * the NDK's real jni.h is ABI-compatible and used by the device build (CMakeLists.txt).
 */
#ifndef S23_JNI_STUB_H
#define S23_JNI_STUB_H

#include <stddef.h>
#include <stdint.h>

typedef int32_t jint;
typedef int64_t jlong;
typedef int8_t jbyte;
typedef int16_t jshort;
typedef float jfloat;
typedef int32_t jsize;

/* mirror the real jni.h C++ inheritance (_jarray derives from _jobject, typed arrays from _jarray) */
struct _jobject {};
struct _jclass : _jobject {};
struct _jarray : _jobject {};
struct _jbyteArray : _jarray {};
struct _jshortArray : _jarray {};
struct _jfloatArray : _jarray {};
struct _jstring : _jobject {};
typedef _jobject *jobject;
typedef _jclass *jclass;
typedef _jarray *jarray;
typedef _jbyteArray *jbyteArray;
typedef _jshortArray *jshortArray;
typedef _jfloatArray *jfloatArray;
typedef _jstring *jstring;

#define JNIEXPORT
#define JNICALL
#define JNI_ABORT 2

struct JNIEnvStub {
  jsize GetArrayLength(jarray) { return 0; }
  jbyte *GetByteArrayElements(jbyteArray, void *) { return NULL; }
  jshort *GetShortArrayElements(jshortArray, void *) { return NULL; }
  jfloat *GetFloatArrayElements(jfloatArray, void *) { return NULL; }
  void ReleaseByteArrayElements(jbyteArray, jbyte *, jint) {}
  void ReleaseShortArrayElements(jshortArray, jshort *, jint) {}
  void ReleaseFloatArrayElements(jfloatArray, jfloat *, jint) {}
  jstring NewStringUTF(const char *) { return NULL; }
};
typedef struct JNIEnvStub JNIEnv;

#endif /* S23_JNI_STUB_H */
