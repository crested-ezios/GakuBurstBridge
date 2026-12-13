#pragma once
#include "NativeProfile.hpp"

namespace gbb {
struct MethodInfo { void* pointer; };
struct Il2CppAccess {
    void* (*domainGet)(){};
    void* (*assemblyOpen)(void*, const char*){};
    void* (*assemblyImage)(void*){};
    void* (*classFind)(void*, const char*, const char*){};
    void* (*classFromType)(const void*){};
    const char* (*className)(void*){};
    const char* (*classNamespace)(void*){};
    void* (*classParent)(void*){};
    void* (*classType)(void*){};
    void* (*typeObject)(void*){};
    const MethodInfo* (*methodFind)(void*, const char*, int){};
    void* (*methodClass)(const MethodInfo*){};
    const void* (*methodReturnType)(const MethodInfo*){};
    uint32_t (*methodFlags)(const MethodInfo*, uint32_t*){};
    bool (*methodIsGeneric)(const MethodInfo*){};
    void* (*runtimeInvoke)(const MethodInfo*, void*, void**, void**){};
    void* (*fieldFind)(void*, const char*){};
    void* (*fieldType)(void*){};
    int (*typeCode)(void*){};
    uint32_t (*fieldFlags)(void*){};
    int (*fieldOffset)(void*){};
    void (*fieldRead)(void*, void*, void*){};
    void* (*objectClass)(void*){};
    void* (*unbox)(void*){};
    int (*valueSize)(void*, uint32_t*){};
    void* (*icall)(const char*){};
    // Optional, read-only reporting exports. They are never called by detours
    // and do not relax the required runtime ABI gates.
    void* (*classFields)(void*, void**){};
    const char* (*fieldName)(void*){};
    char* (*typeName)(void*){};
    void (*freeName)(void*){};
    bool Load() {
        HMODULE module = GetModuleHandleW(L"GameAssembly.dll");
        if (!module) return false;
#define GBB_IMPORT(member, name) \
        member = reinterpret_cast<decltype(member)>(GetProcAddress(module, name)); if (!member) return false
        GBB_IMPORT(domainGet, "il2cpp_domain_get");
        GBB_IMPORT(assemblyOpen, "il2cpp_domain_assembly_open");
        GBB_IMPORT(assemblyImage, "il2cpp_assembly_get_image");
        GBB_IMPORT(classFind, "il2cpp_class_from_name");
        GBB_IMPORT(classParent, "il2cpp_class_get_parent");
        GBB_IMPORT(classType, "il2cpp_class_get_type");
        GBB_IMPORT(typeObject, "il2cpp_type_get_object");
        GBB_IMPORT(methodFind, "il2cpp_class_get_method_from_name");
        GBB_IMPORT(fieldFind, "il2cpp_class_get_field_from_name");
        GBB_IMPORT(fieldType, "il2cpp_field_get_type");
        GBB_IMPORT(typeCode, "il2cpp_type_get_type");
        GBB_IMPORT(fieldFlags, "il2cpp_field_get_flags");
        GBB_IMPORT(fieldOffset, "il2cpp_field_get_offset");
        GBB_IMPORT(fieldRead, "il2cpp_field_get_value");
        GBB_IMPORT(objectClass, "il2cpp_object_get_class");
        GBB_IMPORT(unbox, "il2cpp_object_unbox");
        GBB_IMPORT(valueSize, "il2cpp_class_value_size");
        GBB_IMPORT(icall, "il2cpp_resolve_icall");
#undef GBB_IMPORT
        classFromType = reinterpret_cast<decltype(classFromType)>(GetProcAddress(module, "il2cpp_class_from_type"));
        className = reinterpret_cast<decltype(className)>(GetProcAddress(module, "il2cpp_class_get_name"));
        classNamespace = reinterpret_cast<decltype(classNamespace)>(GetProcAddress(module, "il2cpp_class_get_namespace"));
        methodClass = reinterpret_cast<decltype(methodClass)>(GetProcAddress(module, "il2cpp_method_get_class"));
        methodReturnType = reinterpret_cast<decltype(methodReturnType)>(GetProcAddress(module, "il2cpp_method_get_return_type"));
        methodFlags = reinterpret_cast<decltype(methodFlags)>(GetProcAddress(module, "il2cpp_method_get_flags"));
        methodIsGeneric = reinterpret_cast<decltype(methodIsGeneric)>(GetProcAddress(module, "il2cpp_method_is_generic"));
        runtimeInvoke = reinterpret_cast<decltype(runtimeInvoke)>(GetProcAddress(module, "il2cpp_runtime_invoke"));
        classFields = reinterpret_cast<decltype(classFields)>(GetProcAddress(module, "il2cpp_class_get_fields"));
        fieldName = reinterpret_cast<decltype(fieldName)>(GetProcAddress(module, "il2cpp_field_get_name"));
        typeName = reinterpret_cast<decltype(typeName)>(GetProcAddress(module, "il2cpp_type_get_name"));
        freeName = reinterpret_cast<decltype(freeName)>(GetProcAddress(module, "il2cpp_free"));
        if (!freeName) typeName = nullptr;
        return true;
    }
    void* Class(const char* assembly, const char* space, const char* name) const {
        void* domain = domainGet();
        if (!domain) return nullptr;
        void* a = assemblyOpen(domain, assembly);
        if (!a) return nullptr;
        void* image = assemblyImage(a);
        return image ? classFind(image, space, name) : nullptr;
    }
    void* Field(void* klass, const char* name, int expectedType = -1) const {
        for (; klass; klass = classParent(klass)) {
            void* f = fieldFind(klass, name);
            if (!f) continue;
            if (fieldFlags(f) & 0x10) return nullptr;
            return expectedType < 0 || typeCode(fieldType(f)) == expectedType ? f : nullptr;
        }
        return nullptr;
    }
    bool Offset(void* klass, const char* name, int expected, int type = -1) const {
        void* field = Field(klass, name, type);
        return field && fieldOffset(field) - profile::BoxHeader == expected;
    }
    int ValueOffset(void* field, int valueBytes, int fieldBytes) const {
        if (!field || fieldBytes <= 0 || valueBytes < fieldBytes) return -1;
        const int boxedOffset = fieldOffset(field);
        if (boxedOffset < profile::BoxHeader) return -1;
        const int offset = boxedOffset - profile::BoxHeader;
        return offset <= valueBytes - fieldBytes ? offset : -1;
    }
    int ValueSize(void* klass) const {
        uint32_t alignment{};
        return klass ? valueSize(klass, &alignment) : -1;
    }

    // DMM 2026-11-08 dump, CampusActorAnimationJob.ProcessSwingSkeleton
    // and NativeArray<T>.get_Length. These are inline value types in the job.
    bool JobLayout(void* job, void* swing, profile::JobLayout& out) const {
        if (!classFromType || !className || !classNamespace) return false;
        const int jobSize = ValueSize(job);
        const int swingSize = ValueSize(swing);
        if (jobSize < 0 || jobSize > 4096 || swingSize <= 0) return false;
        auto* swingField = Field(job, "_swingJobSkeleton", 0x11);
        if (!swingField || classFromType(fieldType(swingField)) != swing) return false;
        const int swingOffset = ValueOffset(swingField, jobSize, swingSize);
        const int time = ValueOffset(Field(swing, "_time", 0x0c), swingSize, sizeof(float));
        if (swingOffset <= 0 || swingOffset % alignof(void*) || time < 0 || time % alignof(float)) return false;

        ArrayBuffer hair{}, arm{};
        if (!NativeArrayBuffer(job, "_quartzDriverHairJobBones", jobSize, hair) ||
            !NativeArrayBuffer(job, "_quartzDriverHumanoidArmJobBones", jobSize, arm) ||
            (hair.offset < arm.offset + arm.size && arm.offset < hair.offset + hair.size) ||
            (hair.offset < swingOffset + swingSize && swingOffset < hair.offset + hair.size) ||
            (arm.offset < swingOffset + swingSize && swingOffset < arm.offset + arm.size)) return false;
        out = {hair.offset + hair.buffer, arm.offset + arm.buffer, swingOffset, time};
        return true;
    }
    template<size_t N> bool Layout(void* klass, const profile::Field (&fields)[N]) const {
        for (const auto& field : fields) if (!Offset(klass, field.name, field.offset)) return false;
        return true;
    }
private:
    struct ArrayBuffer { int offset{}, size{}, buffer{}; };
    bool NativeArrayBuffer(void* job, const char* name, int jobSize, ArrayBuffer& out) const {
        auto* field = Field(job, name, 0x15);
        auto* klass = field ? classFromType(fieldType(field)) : nullptr;
        if (!klass) return false;
        const char* type = className(klass);
        const char* ns = classNamespace(klass);
        if (!type || !ns || std::strcmp(type, "NativeArray`1") || std::strcmp(ns, "Unity.Collections")) return false;
        const int size = ValueSize(klass);
        const int offset = ValueOffset(field, jobSize, size);
        const int buffer = ValueOffset(Field(klass, "m_Buffer", 0x0f), size, sizeof(void*));
        const int length = ValueOffset(Field(klass, "m_Length", 0x08), size, sizeof(int32_t));
        if (offset < 0 || offset % alignof(void*) || buffer < 0 || buffer % alignof(void*) ||
            length < 0 || length % alignof(int32_t) ||
            (buffer < length + static_cast<int>(sizeof(int32_t)) && length < buffer + static_cast<int>(sizeof(void*)))) return false;
        out = {offset, size, buffer};
        return true;
    }
};
} // namespace gbb
