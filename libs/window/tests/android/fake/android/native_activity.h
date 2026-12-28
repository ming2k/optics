/* Test-only C surface of the NDK calls made by the service bridges. Only the
 * host test sees this include directory. Never passed to a real VM. */
#ifndef OPTICS_TEST_ANDROID_NATIVE_ACTIVITY_H
#define OPTICS_TEST_ANDROID_NATIVE_ACTIVITY_H

#include <stdint.h>

#define JNICALL
#define JNI_OK 0
#define JNI_EDETACHED (-2)
#define JNI_VERSION_1_6 0x00010006
#define JNI_TRUE 1
#define JNI_FALSE 0
#define JNI_ABORT 2

typedef int64_t jlong;
typedef int32_t jint, jsize;
typedef uint8_t jboolean;
typedef int8_t jbyte;
typedef void *jobject, *jclass, *jstring;
typedef const char *jmethodID, *jfieldID;
typedef struct fake_bytes {
    jsize len;
    jbyte *data;
} *jbyteArray;
typedef union jvalue {
    jobject l;
    jint i;
} jvalue;
typedef struct JNINativeMethod {
    const char *name, *signature;
    void *fnPtr;
} JNINativeMethod;

typedef const struct test_env *JNIEnv;
typedef const struct test_vm *JavaVM;
struct test_vm {
    jint (*GetEnv)(JavaVM *, void **, jint);
    jint (*AttachCurrentThread)(JavaVM *, JNIEnv **, void *);
    jint (*DetachCurrentThread)(JavaVM *);
};
struct test_env {
    jint (*PushLocalFrame)(JNIEnv *, jint);
    jobject (*PopLocalFrame)(JNIEnv *, jobject);
    jboolean (*ExceptionCheck)(JNIEnv *);
    void (*ExceptionClear)(JNIEnv *);
    jobject (*NewGlobalRef)(JNIEnv *, jobject);
    void (*DeleteGlobalRef)(JNIEnv *, jobject);
    jclass (*GetObjectClass)(JNIEnv *, jobject);
    jclass (*FindClass)(JNIEnv *, const char *);
    jfieldID (*GetFieldID)(JNIEnv *, jclass, const char *, const char *);
    jobject (*GetObjectField)(JNIEnv *, jobject, jfieldID);
    jmethodID (*GetMethodID)(JNIEnv *, jclass, const char *, const char *);
    jmethodID (*GetStaticMethodID)(JNIEnv *, jclass, const char *, const char *);
    jint (*RegisterNatives)(JNIEnv *, jclass, const JNINativeMethod *, jint);
    jstring (*NewStringUTF)(JNIEnv *, const char *);
    jobject (*NewObject)(JNIEnv *, jclass, jmethodID, ...);
    jobject (*CallStaticObjectMethod)(JNIEnv *, jclass, jmethodID, ...);
    jobject (*CallObjectMethodA)(JNIEnv *, jobject, jmethodID, const jvalue *);
    void (*CallVoidMethod)(JNIEnv *, jobject, jmethodID, ...);
    jint (*CallIntMethod)(JNIEnv *, jobject, jmethodID, ...);
    jbyteArray (*NewByteArray)(JNIEnv *, jsize);
    void (*SetByteArrayRegion)(JNIEnv *, jbyteArray, jsize, jsize, const jbyte *);
    void (*GetByteArrayRegion)(JNIEnv *, jbyteArray, jsize, jsize, jbyte *);
    jsize (*GetArrayLength)(JNIEnv *, jbyteArray);
    jbyte *(*GetByteArrayElements)(JNIEnv *, jbyteArray, jboolean *);
    void (*ReleaseByteArrayElements)(JNIEnv *, jbyteArray, jbyte *, jint);
};

typedef struct ANativeActivity {
    JavaVM *vm;
    jobject clazz;
} ANativeActivity;
#endif
