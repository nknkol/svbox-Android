// SPDX-License-Identifier: MIT
// Generic SPIR-V sanitizer for Maleoon 916 Vulkan driver compatibility.
//
// Root causes (verified directly on HarmonyOS PC Maleoon 916):
// 1. Maleoon 916's Vulkan SPIR-V compiler parses non-semantic OpName debug strings
//    and silently discards Attachment 0 output (rgba=00000000) when a fragment
//    shader declares `OpName %id "gl_FragData[0]"` (emitted by Mesa Zink's
//    nir_to_spirv for legacy GLSL 1.20 gl_FragColor / gl_FragData[0] shaders).
//    Stripping OpName (5) and OpMemberName (6) is 100% semantically transparent.
// 2. Maleoon 916 rejects `OpCapability GeometryStreams` (54) with
//    "SPV01: Unsupported capability (54)" even when no OpEmitStreamVertex (216)
//    or OpEndStreamPrimitive (217) instruction is present (Mesa Zink emits cap 54
//    unconditionally on synthetic GL_QUADS geometry shaders).
// 3. Maleoon 916's Geometry Shader SPIR-V compiler segfaults when per-vertex
//    BuiltIns (Position/PointSize/ClipDistance/CullDistance) are declared as bare
//    OpVariables instead of members of a Block-decorated gl_PerVertex struct
//    (Mesa Zink's nir_to_spirv emits bare Input arrays and Output variables).
//    Wrapping them in Block-decorated Input/Output structs makes them valid
//    Vulkan SPIR-V and compiles cleanly on Maleoon 916.
// 4. Maleoon 916's SPIR-V compiler drops/zeros interface variables decorated with
//    non-zero `Component` (e.g. Location N Component 0 vec3 + Location N Component 3
//    float emitted by Mesa Zink or ANGLE VaryingPacking). Merging split/offset
//    Vertex Output and Fragment Input variables sharing a Location into a single
//    vec4 variable and rewriting OpLoad / OpStore / OpAccessChain fixes it
//    generically for all OpenGL/Zink/ANGLE shaders.
// 5. Maleoon 916's SPIR-V compiler drops `OpMemberDecorate Offset` for Block /
//    BufferBlock OpTypeStruct members with index >= 256 and falls back to tightly
//    packed (unpadded) member offsets, shifting every UBO field past index 255
//    (e.g. Unity HLSLcc `UnityPerMaterial` blocks with 380+ members under ANGLE).
//    Compacting large Block/BufferBlock structs to only their referenced members
//    (preserving exact explicit byte Offsets and remapping member indices to
//    0..K-1) keeps all member indices << 256 and restores exact std140 reads.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace svbox_spv {

namespace detail {

struct SpvInsn {
    uint16_t op = 0;
    std::vector<uint32_t> args;
};

inline bool IsPerVertexBuiltIn(uint32_t bi) {
    // Position=0, PointSize=1, ClipDistance=3, CullDistance=4
    return bi == 0u || bi == 1u || bi == 3u || bi == 4u;
}

inline bool IsTypeOrConstOrGlobalVarOp(uint16_t op) {
    return (op >= 19u && op <= 44u) || op == 59u;
}

} // namespace detail

inline bool SanitizeSpvForMaleoon(const uint32_t *src, size_t wordCount, std::vector<uint32_t> &out) {
    if (!src || wordCount < 5 || src[0] != 0x07230203u) return false;

    bool hasDebugName = false;
    bool isVertex = false;
    bool isGeometry = false;
    bool isFragment = false;
    bool hasCompDec = false;
    bool hasLargeStruct = false;
    bool hasGeomStreamsCap = false;
    bool usesGeomStreamsOp = false;

    for (size_t i = 5; i < wordCount; ) {
        const uint32_t wc = src[i] >> 16;
        const uint16_t op = static_cast<uint16_t>(src[i] & 0xffffu);
        if (wc == 0 || i + wc > wordCount) return false;
        if (op == 5u || op == 6u) {
            hasDebugName = true;
        } else if (op == 15u && wc >= 4) {
            if (src[i + 1] == 0u) isVertex = true;        // ExecutionModel::Vertex
            else if (src[i + 1] == 3u) isGeometry = true; // ExecutionModel::Geometry
            else if (src[i + 1] == 4u) isFragment = true; // ExecutionModel::Fragment
        } else if (op == 17u && wc == 2 && src[i + 1] == 54u) {
            // OpCapability GeometryStreams(54)
            hasGeomStreamsCap = true;
        } else if (op == 216u || op == 217u) {
            // OpEmitStreamVertex / OpEndStreamPrimitive
            usesGeomStreamsOp = true;
        } else if (op == 71u && wc >= 4 && src[i + 2] == 31u) {
            // OpDecorate %id Component <c>
            hasCompDec = true;
        } else if (op == 30u && wc > 202u) {
            // OpTypeStruct with > 200 members (Maleoon 916 drops OpMemberDecorate Offset for idx >= 256)
            hasLargeStruct = true;
        }
        i += wc;
    }

    const bool stripGeomStreams = hasGeomStreamsCap && !usesGeomStreamsOp;
    const bool needFullPass = isGeometry || ((isFragment || isVertex) && hasCompDec) || hasLargeStruct;

    // Fast path: no debug names, no unused GeometryStreams cap, no structural rewrite
    if (!hasDebugName && !stripGeomStreams && !needFullPass) {
        return false;
    }

    // Simple stream-filter path when only stripping OpName/OpMemberName/GeometryStreams
    if (!needFullPass) {
        out.clear();
        out.reserve(wordCount);
        out.insert(out.end(), src, src + 5);
        for (size_t i = 5; i < wordCount; ) {
            const uint32_t wc = src[i] >> 16;
            const uint16_t op = static_cast<uint16_t>(src[i] & 0xffffu);
            if (op == 5u || op == 6u || (stripGeomStreams && op == 17u && wc == 2 && src[i + 1] == 54u)) {
                i += wc;
                continue;
            }
            out.insert(out.end(), src + i, src + i + wc);
            i += wc;
        }
        return true;
    }

    std::vector<detail::SpvInsn> insns;
    insns.reserve(wordCount / 3);
    for (size_t i = 5; i < wordCount; ) {
        const uint32_t wc = src[i] >> 16;
        const uint16_t op = static_cast<uint16_t>(src[i] & 0xffffu);
        if (wc == 0 || i + wc > wordCount) return false;
        detail::SpvInsn ins;
        ins.op = op;
        if (wc > 1) {
            ins.args.assign(src + i + 1, src + i + wc);
        }
        insns.push_back(std::move(ins));
        i += wc;
    }

    uint32_t bound = src[3];
    auto allocId = [&bound]() -> uint32_t { return bound++; };

    struct PtrInfo { uint32_t sc = 0; uint32_t pointee = 0; };
    struct ArrInfo { uint32_t elem = 0; uint32_t lenId = 0; };
    struct VecInfo { uint32_t elem = 0; uint32_t count = 0; };
    struct VarInfo { uint32_t ptrType = 0; uint32_t sc = 0; };

    std::unordered_map<uint32_t, uint32_t> varBuiltIn;
    std::unordered_map<uint32_t, uint32_t> varLoc;
    std::unordered_map<uint32_t, uint32_t> varComp;
    std::unordered_map<uint32_t, std::vector<uint32_t>> varInterp;
    std::unordered_set<uint32_t> blockStructs; // Block(2) or BufferBlock(3)
    std::unordered_map<uint32_t, std::vector<uint32_t>> typeStructMembers;
    std::unordered_map<uint32_t, PtrInfo> typePtr;
    std::unordered_map<uint32_t, ArrInfo> typeArr;
    std::unordered_map<uint32_t, VecInfo> typeVec;
    std::unordered_set<uint32_t> typeScalar32;
    std::unordered_set<uint32_t> typeInt32;
    std::unordered_map<uint32_t, uint32_t> vec4TypeByScalar;
    std::unordered_map<uint32_t, uint32_t> ptrInTypeByPointee;
    std::unordered_map<uint32_t, uint32_t> ptrOutTypeByPointee;
    std::unordered_map<uint32_t, VarInfo> vars;
    std::vector<uint32_t> varOrder;
    uint32_t typeU32 = 0;
    std::unordered_map<uint32_t, uint32_t> constU32;    // value -> id (unsigned 32-bit)
    std::unordered_map<uint32_t, uint32_t> constIntVal; // constId -> value (any 32-bit int)

    for (const auto &ins : insns) {
        if (ins.op == 71u && ins.args.size() >= 2) {
            uint32_t tid = ins.args[0];
            uint32_t dec = ins.args[1];
            if (dec == 2u || dec == 3u) {
                blockStructs.insert(tid);
            } else if (dec == 11u && ins.args.size() >= 3) {
                varBuiltIn[tid] = ins.args[2];
            } else if (dec == 30u && ins.args.size() >= 3) {
                varLoc[tid] = ins.args[2];
            } else if (dec == 31u && ins.args.size() >= 3) {
                varComp[tid] = ins.args[2];
            } else if (dec == 13u || dec == 14u || dec == 16u || dec == 17u) {
                // NoPerspective(13), Flat(14), Centroid(16), Sample(17)
                varInterp[tid].push_back(dec);
            }
        } else if (ins.op == 21u && ins.args.size() >= 3 && ins.args[1] == 32u) {
            typeScalar32.insert(ins.args[0]);
            typeInt32.insert(ins.args[0]);
            if (ins.args[2] == 0u && typeU32 == 0) typeU32 = ins.args[0];
        } else if (ins.op == 22u && ins.args.size() >= 2 && ins.args[1] == 32u) {
            typeScalar32.insert(ins.args[0]);
        } else if (ins.op == 23u && ins.args.size() >= 3) {
            typeVec[ins.args[0]] = VecInfo{ins.args[1], ins.args[2]};
            if (ins.args[2] == 4u && vec4TypeByScalar.find(ins.args[1]) == vec4TypeByScalar.end()) {
                vec4TypeByScalar[ins.args[1]] = ins.args[0];
            }
        } else if (ins.op == 30u && ins.args.size() >= 2) {
            typeStructMembers[ins.args[0]].assign(ins.args.begin() + 1, ins.args.end());
        } else if (ins.op == 32u && ins.args.size() >= 3) {
            typePtr[ins.args[0]] = PtrInfo{ins.args[1], ins.args[2]};
            if (ins.args[1] == 1u && ptrInTypeByPointee.find(ins.args[2]) == ptrInTypeByPointee.end()) {
                ptrInTypeByPointee[ins.args[2]] = ins.args[0];
            } else if (ins.args[1] == 3u && ptrOutTypeByPointee.find(ins.args[2]) == ptrOutTypeByPointee.end()) {
                ptrOutTypeByPointee[ins.args[2]] = ins.args[0];
            }
        } else if (ins.op == 28u && ins.args.size() >= 3) {
            typeArr[ins.args[0]] = ArrInfo{ins.args[1], ins.args[2]};
        } else if (ins.op == 59u && ins.args.size() >= 3) {
            vars[ins.args[1]] = VarInfo{ins.args[0], ins.args[2]};
            varOrder.push_back(ins.args[1]);
        } else if (ins.op == 43u && ins.args.size() >= 3) {
            if (typeU32 != 0 && ins.args[0] == typeU32) {
                if (constU32.find(ins.args[2]) == constU32.end()) {
                    constU32[ins.args[2]] = ins.args[1];
                }
            }
            if (typeInt32.find(ins.args[0]) != typeInt32.end()) {
                constIntVal[ins.args[1]] = ins.args[2];
            }
        }
    }

    struct BareMember {
        uint32_t varId = 0;
        uint32_t builtIn = 0;
        uint32_t elemType = 0;
        uint32_t origPtrType = 0;
        uint32_t memberIdx = 0;
    };

    std::vector<BareMember> inMembers;
    std::vector<BareMember> outMembers;
    std::unordered_map<uint32_t, uint32_t> inVarToIdx;
    std::unordered_map<uint32_t, uint32_t> outVarToIdx;
    uint32_t inArrLenId = 0;

    if (isGeometry) {
        for (uint32_t vid : varOrder) {
            auto bit = varBuiltIn.find(vid);
            if (bit == varBuiltIn.end() || !detail::IsPerVertexBuiltIn(bit->second)) continue;
            const auto &vi = vars[vid];
            auto pit = typePtr.find(vi.ptrType);
            if (pit == typePtr.end()) continue;
            if (vi.sc == 1u) { // StorageClass Input
                auto ait = typeArr.find(pit->second.pointee);
                if (ait == typeArr.end()) continue;
                if (inArrLenId == 0) {
                    inArrLenId = ait->second.lenId;
                } else if (inArrLenId != ait->second.lenId) {
                    continue; // Mismatched input array length; leave untouched
                }
                uint32_t idx = static_cast<uint32_t>(inMembers.size());
                inMembers.push_back(BareMember{vid, bit->second, ait->second.elem, vi.ptrType, idx});
                inVarToIdx[vid] = idx;
            } else if (vi.sc == 3u) { // StorageClass Output
                uint32_t idx = static_cast<uint32_t>(outMembers.size());
                outMembers.push_back(BareMember{vid, bit->second, pit->second.pointee, vi.ptrType, idx});
                outVarToIdx[vid] = idx;
            }
        }
    }

    // Pass 4: Interface Component merging for Fragment Inputs (sc=1) and Vertex Outputs (sc=3)
    struct CompVar {
        uint32_t varId = 0;
        uint32_t origType = 0;
        uint32_t scalarType = 0;
        uint32_t comp = 0;
        uint32_t count = 0;
        std::vector<uint32_t> interp;
    };
    struct MergedLoc {
        uint32_t sc = 0; // 1 = Input, 3 = Output
        uint32_t loc = 0;
        uint32_t scalarType = 0;
        uint32_t vec4Type = 0;
        bool allocVec4 = false;
        uint32_t ptrVec4 = 0;
        bool allocPtrVec4 = false;
        uint32_t ptrScalar = 0;
        bool allocPtrScalar = false;
        uint32_t mergedVarId = 0;
        std::vector<uint32_t> interp;
    };
    struct MergeTarget {
        uint32_t sc = 0;
        uint32_t mergedVarId = 0;
        uint32_t vec4Type = 0;
        uint32_t scalarType = 0;
        uint32_t ptrScalar = 0;
        uint32_t origType = 0;
        uint32_t comp = 0;
        uint32_t count = 0;
    };

    std::vector<MergedLoc> mergedLocs;
    std::unordered_map<uint32_t, MergeTarget> mergeMap;
    std::set<uint32_t> neededU32Values;

    if ((isFragment || isVertex) && hasCompDec) {
        const uint32_t targetSc = isFragment ? 1u : 3u;
        std::map<uint32_t, std::vector<CompVar>> byLoc;
        std::unordered_map<uint32_t, CompVar> candInfo;
        for (uint32_t vid : varOrder) {
            const auto &vi = vars[vid];
            if (vi.sc != targetSc) continue;
            if (varBuiltIn.find(vid) != varBuiltIn.end()) continue;
            auto lit = varLoc.find(vid);
            if (lit == varLoc.end()) continue;
            auto pit = typePtr.find(vi.ptrType);
            if (pit == typePtr.end()) continue;
            uint32_t pt = pit->second.pointee;
            uint32_t scalarT = 0, cnt = 0;
            if (typeScalar32.find(pt) != typeScalar32.end()) {
                scalarT = pt;
                cnt = 1u;
            } else {
                auto vit = typeVec.find(pt);
                if (vit != typeVec.end() && typeScalar32.find(vit->second.elem) != typeScalar32.end() &&
                    vit->second.count >= 2u && vit->second.count <= 4u) {
                    scalarT = vit->second.elem;
                    cnt = vit->second.count;
                }
            }
            if (scalarT == 0) continue;
            uint32_t c = 0;
            auto cit = varComp.find(vid);
            if (cit != varComp.end()) c = cit->second;
            std::vector<uint32_t> interp;
            auto iit = varInterp.find(vid);
            if (iit != varInterp.end()) {
                interp = iit->second;
                std::sort(interp.begin(), interp.end());
            }
            CompVar cv{vid, pt, scalarT, c, cnt, std::move(interp)};
            candInfo[vid] = cv;
            byLoc[lit->second].push_back(std::move(cv));
        }

        std::unordered_set<uint32_t> varBadUse;
        std::unordered_set<uint32_t> varDynIdx;
        bool inFunctions = false;
        for (const auto &ins : insns) {
            if (ins.op == 54u) inFunctions = true;
            if (!inFunctions) continue;
            const uint16_t op = ins.op;
            const auto &a = ins.args;
            for (size_t ai = 0; ai < a.size(); ++ai) {
                auto cit = candInfo.find(a[ai]);
                if (cit == candInfo.end()) continue;
                const uint32_t vid = a[ai];
                const auto &cv = cit->second;
                if (op == 61u && ai == 2 && a.size() >= 3) continue;
                if (op == 62u && ai == 0 && a.size() >= 2 && targetSc == 3u) continue;
                if ((op == 65u || op == 66u) && ai == 2 && a.size() >= 4 && cv.count >= 2u) {
                    auto ivIt = constIntVal.find(a[3]);
                    if (ivIt != constIntVal.end()) {
                        if (ivIt->second < cv.count && cv.comp + ivIt->second < 4u) continue;
                    } else if (cv.comp == 0u) {
                        continue;
                    } else {
                        varDynIdx.insert(vid);
                        continue;
                    }
                }
                varBadUse.insert(vid);
            }
        }

        auto &ptrMap = (targetSc == 1u) ? ptrInTypeByPointee : ptrOutTypeByPointee;
        for (const auto &kv : byLoc) {
            const uint32_t loc = kv.first;
            const auto &grp = kv.second;
            bool needMerge = (grp.size() >= 2);
            for (const auto &v : grp) {
                if (v.comp > 0u) needMerge = true;
            }
            if (!needMerge) continue;
            bool ok = true;
            uint32_t scalarT = grp[0].scalarType;
            const auto &interp0 = grp[0].interp;
            uint32_t usedMask = 0;
            for (const auto &v : grp) {
                if (v.scalarType != scalarT || v.interp != interp0 ||
                    v.comp + v.count > 4u ||
                    varBadUse.find(v.varId) != varBadUse.end() ||
                    varDynIdx.find(v.varId) != varDynIdx.end()) {
                    ok = false;
                    break;
                }
                for (uint32_t k = 0; k < v.count; ++k) {
                    uint32_t bit = 1u << (v.comp + k);
                    if (usedMask & bit) { ok = false; break; }
                    usedMask |= bit;
                }
                if (!ok) break;
            }
            if (!ok) continue;

            MergedLoc ml{};
            ml.sc = targetSc;
            ml.loc = loc;
            ml.scalarType = scalarT;
            ml.interp = interp0;
            auto v4it = vec4TypeByScalar.find(scalarT);
            if (v4it != vec4TypeByScalar.end()) {
                ml.vec4Type = v4it->second;
            } else {
                ml.vec4Type = allocId();
                ml.allocVec4 = true;
                vec4TypeByScalar[scalarT] = ml.vec4Type;
            }
            auto p4it = ptrMap.find(ml.vec4Type);
            if (p4it != ptrMap.end()) {
                ml.ptrVec4 = p4it->second;
            } else {
                ml.ptrVec4 = allocId();
                ml.allocPtrVec4 = true;
                ptrMap[ml.vec4Type] = ml.ptrVec4;
            }
            if (targetSc == 3u) {
                auto psit = ptrMap.find(scalarT);
                if (psit != ptrMap.end()) {
                    ml.ptrScalar = psit->second;
                } else {
                    ml.ptrScalar = allocId();
                    ml.allocPtrScalar = true;
                    ptrMap[scalarT] = ml.ptrScalar;
                }
            }
            ml.mergedVarId = allocId();
            for (uint32_t k = 0; k < 4u; ++k) neededU32Values.insert(k);
            for (const auto &v : grp) {
                mergeMap[v.varId] = MergeTarget{
                    targetSc, ml.mergedVarId, ml.vec4Type, scalarT, ml.ptrScalar, v.origType, v.comp, v.count};
            }
            mergedLocs.push_back(std::move(ml));
        }
    }

    // Pass 5: Compact large Block / BufferBlock OpTypeStruct (> 200 members) to referenced members only.
    // Maleoon 916 drops OpMemberDecorate Offset for struct member indices >= 256 and falls back to
    // tightly-packed (unpadded) offsets. Removing unused members keeps explicit byte Offsets identical
    // while reducing member indices well below 256.
    struct CompactStructPlan {
        std::vector<uint32_t> keptOldIndices;
        std::unordered_map<uint32_t, uint32_t> oldToNew;
    };
    std::unordered_map<uint32_t, CompactStructPlan> compactStructs; // structId -> plan
    std::unordered_map<uint32_t, uint32_t> compactVarToStruct;      // varId -> structId

    if (hasLargeStruct) {
        std::unordered_set<uint32_t> candStructs;
        for (const auto &kv : typeStructMembers) {
            if (kv.second.size() > 200u && blockStructs.find(kv.first) != blockStructs.end()) {
                candStructs.insert(kv.first);
            }
        }
        if (!candStructs.empty()) {
            // Disqualify any candidate struct used inside another type (array/struct/function)
            std::unordered_set<uint32_t> badStructs;
            for (const auto &ins : insns) {
                if (ins.op == 28u || ins.op == 29u) { // OpTypeArray / OpTypeRuntimeArray
                    if (ins.args.size() >= 2 && candStructs.count(ins.args[1])) badStructs.insert(ins.args[1]);
                } else if (ins.op == 30u && ins.args.size() >= 2) { // Nested inside another OpTypeStruct
                    for (size_t k = 1; k < ins.args.size(); ++k) {
                        if (candStructs.count(ins.args[k])) badStructs.insert(ins.args[k]);
                    }
                } else if (ins.op == 33u && ins.args.size() >= 2) { // OpTypeFunction
                    for (size_t k = 1; k < ins.args.size(); ++k) {
                        if (candStructs.count(ins.args[k])) badStructs.insert(ins.args[k]);
                    }
                }
            }

            // Map global OpVariables whose pointer pointee is a candidate struct
            std::unordered_map<uint32_t, uint32_t> candVarToStruct;
            for (uint32_t vid : varOrder) {
                const auto &vi = vars[vid];
                auto pit = typePtr.find(vi.ptrType);
                if (pit == typePtr.end()) continue;
                uint32_t pt = pit->second.pointee;
                if (candStructs.count(pt) && !badStructs.count(pt)) {
                    candVarToStruct[vid] = pt;
                }
            }

            // Validate every function-body reference to candVarToStruct and collect used member indices
            std::unordered_map<uint32_t, std::set<uint32_t>> structUsedMembers;
            bool inFunctions = false;
            for (const auto &ins : insns) {
                if (ins.op == 54u) inFunctions = true;
                if (!inFunctions) continue;
                const uint16_t op = ins.op;
                const auto &a = ins.args;
                for (size_t ai = 0; ai < a.size(); ++ai) {
                    auto vit = candVarToStruct.find(a[ai]);
                    if (vit == candVarToStruct.end()) continue;
                    uint32_t sid = vit->second;
                    if (badStructs.count(sid)) continue;
                    if ((op == 65u || op == 66u) && ai == 2 && a.size() >= 4) {
                        auto ivIt = constIntVal.find(a[3]);
                        if (ivIt != constIntVal.end() && ivIt->second < typeStructMembers[sid].size()) {
                            structUsedMembers[sid].insert(ivIt->second);
                            continue;
                        }
                    }
                    badStructs.insert(sid);
                }
            }

            for (uint32_t sid : candStructs) {
                if (badStructs.count(sid)) continue;
                auto &used = structUsedMembers[sid];
                if (used.empty()) used.insert(0u);
                if (used.size() >= typeStructMembers[sid].size()) continue;
                CompactStructPlan plan;
                plan.keptOldIndices.assign(used.begin(), used.end());
                for (uint32_t newIdx = 0; newIdx < static_cast<uint32_t>(plan.keptOldIndices.size()); ++newIdx) {
                    plan.oldToNew[plan.keptOldIndices[newIdx]] = newIdx;
                    neededU32Values.insert(newIdx);
                }
                compactStructs[sid] = std::move(plan);
            }
            for (const auto &kv : candVarToStruct) {
                if (compactStructs.count(kv.second)) {
                    compactVarToStruct[kv.first] = kv.second;
                }
            }
        }
    }

    const bool wrapIn = !inMembers.empty();
    const bool wrapOut = !outMembers.empty();
    const bool mergeCompVars = !mergedLocs.empty();
    const bool doCompactStructs = !compactStructs.empty();
    if (!hasDebugName && !stripGeomStreams && !wrapIn && !wrapOut && !mergeCompVars && !doCompactStructs) {
        return false;
    }

    uint32_t inStructT = 0, inArrT = 0, inPtrT = 0, inVarId = 0;
    if (wrapIn) {
        inStructT = allocId();
        inArrT = allocId();
        inPtrT = allocId();
        inVarId = allocId();
    }
    uint32_t outStructT = 0, outPtrT = 0, outVarId = 0;
    if (wrapOut) {
        outStructT = allocId();
        outPtrT = allocId();
        outVarId = allocId();
    }

    const uint32_t maxGsIdx = static_cast<uint32_t>(std::max(inMembers.size(), outMembers.size()));
    for (uint32_t k = 0; k < maxGsIdx; ++k) neededU32Values.insert(k);

    bool needTypeU32 = false;
    std::vector<std::pair<uint32_t, uint32_t>> newConstsU32; // (val, id)
    if (!neededU32Values.empty()) {
        if (typeU32 == 0) {
            typeU32 = allocId();
            needTypeU32 = true;
        }
        for (uint32_t val : neededU32Values) {
            if (constU32.find(val) == constU32.end()) {
                uint32_t cid = allocId();
                constU32[val] = cid;
                newConstsU32.emplace_back(val, cid);
            }
        }
    }

    std::vector<detail::SpvInsn> outInsns;
    outInsns.reserve(insns.size() + 64);

    bool emittedDecs = false;
    bool emittedNewGlobals = false;

    auto emitBlockDecorations = [&]() {
        if (wrapIn) {
            for (const auto &m : inMembers) {
                outInsns.push_back(detail::SpvInsn{72u, {inStructT, m.memberIdx, 11u, m.builtIn}});
            }
            outInsns.push_back(detail::SpvInsn{71u, {inStructT, 2u}}); // Block
        }
        if (wrapOut) {
            for (const auto &m : outMembers) {
                outInsns.push_back(detail::SpvInsn{72u, {outStructT, m.memberIdx, 11u, m.builtIn}});
            }
            outInsns.push_back(detail::SpvInsn{71u, {outStructT, 2u}}); // Block
        }
        for (const auto &ml : mergedLocs) {
            outInsns.push_back(detail::SpvInsn{71u, {ml.mergedVarId, 30u, ml.loc}}); // Location
            for (uint32_t dec : ml.interp) {
                outInsns.push_back(detail::SpvInsn{71u, {ml.mergedVarId, dec}});
            }
        }
    };

    auto emitNewTypesAndVars = [&]() {
        if (needTypeU32) {
            outInsns.push_back(detail::SpvInsn{21u, {typeU32, 32u, 0u}});
        }
        for (const auto &kv : newConstsU32) {
            outInsns.push_back(detail::SpvInsn{43u, {typeU32, kv.second, kv.first}});
        }
        if (wrapIn) {
            detail::SpvInsn st{30u, {inStructT}};
            for (const auto &m : inMembers) st.args.push_back(m.elemType);
            outInsns.push_back(std::move(st));
            outInsns.push_back(detail::SpvInsn{28u, {inArrT, inStructT, inArrLenId}});
            outInsns.push_back(detail::SpvInsn{32u, {inPtrT, 1u, inArrT}});
            outInsns.push_back(detail::SpvInsn{59u, {inPtrT, inVarId, 1u}});
        }
        if (wrapOut) {
            detail::SpvInsn st{30u, {outStructT}};
            for (const auto &m : outMembers) st.args.push_back(m.elemType);
            outInsns.push_back(std::move(st));
            outInsns.push_back(detail::SpvInsn{32u, {outPtrT, 3u, outStructT}});
            outInsns.push_back(detail::SpvInsn{59u, {outPtrT, outVarId, 3u}});
        }
        for (const auto &ml : mergedLocs) {
            if (ml.allocVec4) {
                outInsns.push_back(detail::SpvInsn{23u, {ml.vec4Type, ml.scalarType, 4u}});
            }
            if (ml.allocPtrVec4) {
                outInsns.push_back(detail::SpvInsn{32u, {ml.ptrVec4, ml.sc, ml.vec4Type}});
            }
            if (ml.allocPtrScalar) {
                outInsns.push_back(detail::SpvInsn{32u, {ml.ptrScalar, ml.sc, ml.scalarType}});
            }
            outInsns.push_back(detail::SpvInsn{59u, {ml.ptrVec4, ml.mergedVarId, ml.sc}});
        }
    };

    for (const auto &ins : insns) {
        const uint16_t op = ins.op;
        const auto &a = ins.args;

        if (op == 5u || op == 6u) continue;
        if (stripGeomStreams && op == 17u && a.size() == 1 && a[0] == 54u) continue;

        // Update OpEntryPoint interface list: replace wrapped GS vars and merged Component vars
        if (op == 15u && a.size() >= 3 && (wrapIn || wrapOut || mergeCompVars)) {
            size_t ifaceStart = 2;
            while (ifaceStart < a.size()) {
                uint32_t w = a[ifaceStart++];
                if ((w & 0x000000ffu) == 0 || (w & 0x0000ff00u) == 0 ||
                    (w & 0x00ff0000u) == 0 || (w & 0xff000000u) == 0) {
                    break;
                }
            }
            detail::SpvInsn ep{15u, {}};
            ep.args.insert(ep.args.end(), a.begin(), a.begin() + static_cast<ptrdiff_t>(ifaceStart));
            bool addedIn = false;
            bool addedOut = false;
            std::unordered_set<uint32_t> addedMerged;
            for (size_t k = ifaceStart; k < a.size(); ++k) {
                uint32_t id = a[k];
                if (inVarToIdx.find(id) != inVarToIdx.end()) {
                    if (!addedIn) { ep.args.push_back(inVarId); addedIn = true; }
                } else if (outVarToIdx.find(id) != outVarToIdx.end()) {
                    if (!addedOut) { ep.args.push_back(outVarId); addedOut = true; }
                } else {
                    auto mit = mergeMap.find(id);
                    if (mit != mergeMap.end()) {
                        if (addedMerged.insert(mit->second.mergedVarId).second) {
                            ep.args.push_back(mit->second.mergedVarId);
                        }
                    } else {
                        ep.args.push_back(id);
                    }
                }
            }
            outInsns.push_back(std::move(ep));
            continue;
        }

        // Remap or drop OpMemberDecorate (72) / OpMemberDecorateString (5633) for compacted structs
        if ((op == 72u || op == 5633u) && a.size() >= 3 && doCompactStructs) {
            auto csIt = compactStructs.find(a[0]);
            if (csIt != compactStructs.end()) {
                auto mapIt = csIt->second.oldToNew.find(a[1]);
                if (mapIt == csIt->second.oldToNew.end()) {
                    continue; // Unused member decoration
                }
                detail::SpvInsn md = ins;
                md.args[1] = mapIt->second;
                outInsns.push_back(std::move(md));
                continue;
            }
        }

        // Drop old decorations on wrapped GS BuiltIn vars or merged Component vars
        if (op == 71u && a.size() >= 2) {
            if (a.size() >= 3 && a[1] == 11u &&
                (inVarToIdx.find(a[0]) != inVarToIdx.end() || outVarToIdx.find(a[0]) != outVarToIdx.end())) {
                continue;
            }
            if (mergeMap.find(a[0]) != mergeMap.end()) {
                continue;
            }
        }

        if (!emittedDecs && detail::IsTypeOrConstOrGlobalVarOp(op)) {
            emitBlockDecorations();
            emittedDecs = true;
        }

        // Rewrite compacted OpTypeStruct (30)
        if (op == 30u && a.size() >= 2 && doCompactStructs) {
            auto csIt = compactStructs.find(a[0]);
            if (csIt != compactStructs.end()) {
                detail::SpvInsn st{30u, {a[0]}};
                st.args.reserve(1 + csIt->second.keptOldIndices.size());
                const auto &origMembers = typeStructMembers[a[0]];
                for (uint32_t oldIdx : csIt->second.keptOldIndices) {
                    st.args.push_back(origMembers[oldIdx]);
                }
                outInsns.push_back(std::move(st));
                continue;
            }
        }

        // Drop old bare OpVariables
        if (op == 59u && a.size() >= 3 &&
            (inVarToIdx.find(a[1]) != inVarToIdx.end() ||
             outVarToIdx.find(a[1]) != outVarToIdx.end() ||
             mergeMap.find(a[1]) != mergeMap.end())) {
            continue;
        }

        // Emit new Block structs/vars/consts right before the first OpFunction
        if (!emittedNewGlobals && op == 54u) {
            emitNewTypesAndVars();
            emittedNewGlobals = true;
        }

        // Rewrite OpAccessChain (65) / OpInBoundsAccessChain (66)
        if ((op == 65u || op == 66u) && a.size() >= 3) {
            auto iit = inVarToIdx.find(a[2]);
            if (iit != inVarToIdx.end() && a.size() >= 4) {
                detail::SpvInsn ac{op, {a[0], a[1], inVarId, a[3], constU32[iit->second]}};
                ac.args.insert(ac.args.end(), a.begin() + 4, a.end());
                outInsns.push_back(std::move(ac));
                continue;
            }
            auto oit = outVarToIdx.find(a[2]);
            if (oit != outVarToIdx.end()) {
                detail::SpvInsn ac{op, {a[0], a[1], outVarId, constU32[oit->second]}};
                ac.args.insert(ac.args.end(), a.begin() + 3, a.end());
                outInsns.push_back(std::move(ac));
                continue;
            }
            auto mit = mergeMap.find(a[2]);
            if (mit != mergeMap.end() && a.size() >= 4) {
                const auto &mt = mit->second;
                uint32_t newIdxId = a[3];
                auto ivIt = constIntVal.find(a[3]);
                if (ivIt != constIntVal.end()) {
                    newIdxId = constU32[mt.comp + ivIt->second];
                }
                detail::SpvInsn ac{op, {a[0], a[1], mt.mergedVarId, newIdxId}};
                ac.args.insert(ac.args.end(), a.begin() + 4, a.end());
                outInsns.push_back(std::move(ac));
                continue;
            }
            auto cvIt = compactVarToStruct.find(a[2]);
            if (cvIt != compactVarToStruct.end() && a.size() >= 4) {
                uint32_t oldIdx = constIntVal[a[3]];
                uint32_t newIdx = compactStructs[cvIt->second].oldToNew[oldIdx];
                detail::SpvInsn ac = ins;
                ac.args[3] = constU32[newIdx];
                outInsns.push_back(std::move(ac));
                continue;
            }
        }

        // Rewrite direct OpStore to wrapped GS Output var or merged VS Output var
        if (op == 62u && a.size() >= 2) {
            auto oit = outVarToIdx.find(a[0]);
            if (oit != outVarToIdx.end()) {
                uint32_t tmp = allocId();
                const auto &m = outMembers[oit->second];
                outInsns.push_back(detail::SpvInsn{65u, {m.origPtrType, tmp, outVarId, constU32[oit->second]}});
                detail::SpvInsn st{62u, {tmp}};
                st.args.insert(st.args.end(), a.begin() + 1, a.end());
                outInsns.push_back(std::move(st));
                continue;
            }
            auto mit = mergeMap.find(a[0]);
            if (mit != mergeMap.end()) {
                const auto &mt = mit->second;
                if (mt.count == 4u && mt.comp == 0u) {
                    detail::SpvInsn st{62u, {mt.mergedVarId}};
                    st.args.insert(st.args.end(), a.begin() + 1, a.end());
                    outInsns.push_back(std::move(st));
                } else if (mt.count == 1u) {
                    uint32_t ptrId = allocId();
                    outInsns.push_back(detail::SpvInsn{65u, {mt.ptrScalar, ptrId, mt.mergedVarId, constU32[mt.comp]}});
                    detail::SpvInsn st{62u, {ptrId}};
                    st.args.insert(st.args.end(), a.begin() + 1, a.end());
                    outInsns.push_back(std::move(st));
                } else {
                    for (uint32_t k = 0; k < mt.count; ++k) {
                        uint32_t elemId = allocId();
                        uint32_t ptrId = allocId();
                        outInsns.push_back(detail::SpvInsn{81u, {mt.scalarType, elemId, a[1], k}}); // OpCompositeExtract
                        outInsns.push_back(detail::SpvInsn{65u, {mt.ptrScalar, ptrId, mt.mergedVarId, constU32[mt.comp + k]}});
                        detail::SpvInsn st{62u, {ptrId, elemId}};
                        if (a.size() > 2) st.args.insert(st.args.end(), a.begin() + 2, a.end());
                        outInsns.push_back(std::move(st));
                    }
                }
                continue;
            }
        }

        // Rewrite direct OpLoad from wrapped GS Output var or merged Component var
        if (op == 61u && a.size() >= 3) {
            auto oit = outVarToIdx.find(a[2]);
            if (oit != outVarToIdx.end()) {
                uint32_t tmp = allocId();
                const auto &m = outMembers[oit->second];
                outInsns.push_back(detail::SpvInsn{65u, {m.origPtrType, tmp, outVarId, constU32[oit->second]}});
                detail::SpvInsn ld{61u, {a[0], a[1], tmp}};
                ld.args.insert(ld.args.end(), a.begin() + 3, a.end());
                outInsns.push_back(std::move(ld));
                continue;
            }
            auto mit = mergeMap.find(a[2]);
            if (mit != mergeMap.end()) {
                const auto &mt = mit->second;
                if (mt.count == 4u && mt.comp == 0u) {
                    detail::SpvInsn ld{61u, {a[0], a[1], mt.mergedVarId}};
                    ld.args.insert(ld.args.end(), a.begin() + 3, a.end());
                    outInsns.push_back(std::move(ld));
                } else {
                    uint32_t tmp = allocId();
                    detail::SpvInsn ld{61u, {mt.vec4Type, tmp, mt.mergedVarId}};
                    ld.args.insert(ld.args.end(), a.begin() + 3, a.end());
                    outInsns.push_back(std::move(ld));
                    if (mt.count == 1u) {
                        outInsns.push_back(detail::SpvInsn{81u, {a[0], a[1], tmp, mt.comp}}); // OpCompositeExtract
                    } else {
                        detail::SpvInsn sh{79u, {a[0], a[1], tmp, tmp}}; // OpVectorShuffle
                        for (uint32_t k = 0; k < mt.count; ++k) sh.args.push_back(mt.comp + k);
                        outInsns.push_back(std::move(sh));
                    }
                }
                continue;
            }
        }

        outInsns.push_back(ins);
    }

    out.clear();
    out.reserve(wordCount + 128);
    out.push_back(src[0]);
    out.push_back(src[1]);
    out.push_back(src[2]);
    out.push_back(bound);
    out.push_back(src[4]);
    for (const auto &ins : outInsns) {
        const uint32_t wc = static_cast<uint32_t>(ins.args.size() + 1);
        out.push_back((wc << 16) | static_cast<uint32_t>(ins.op));
        out.insert(out.end(), ins.args.begin(), ins.args.end());
    }
    return true;
}

} // namespace svbox_spv
