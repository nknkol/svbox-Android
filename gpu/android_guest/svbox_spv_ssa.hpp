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
// 4. Maleoon 916's Fragment Shader SPIR-V compiler drops/zeros Input variables
//    decorated with non-zero `Component` (e.g. Location 1 Component 0 vec2 +
//    Location 1 Component 3 float emitted by Mesa Zink for gl_TexCoord[0].stq
//    projective sampling, causing q=0 -> uv=inf -> single corner texel!).
//    Merging split/offset Input components sharing a Location into a single vec4
//    Input variable and extracting/shuffling components on OpLoad fixes it
//    generically for all OpenGL/Zink shaders.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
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
    bool isGeometry = false;
    bool isFragment = false;
    bool hasCompDec = false;
    bool hasGeomStreamsCap = false;
    bool usesGeomStreamsOp = false;

    for (size_t i = 5; i < wordCount; ) {
        const uint32_t wc = src[i] >> 16;
        const uint16_t op = static_cast<uint16_t>(src[i] & 0xffffu);
        if (wc == 0 || i + wc > wordCount) return false;
        if (op == 5u || op == 6u) {
            hasDebugName = true;
        } else if (op == 15u && wc >= 4) {
            if (src[i + 1] == 3u) isGeometry = true;      // ExecutionModel::Geometry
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
        }
        i += wc;
    }

    const bool stripGeomStreams = hasGeomStreamsCap && !usesGeomStreamsOp;
    const bool needFullPass = isGeometry || (isFragment && hasCompDec);

    // Fast path: no debug names, no unused GeometryStreams cap, no GS/FS structural rewrite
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
    std::unordered_set<uint32_t> varHasAccessChain;
    std::unordered_map<uint32_t, PtrInfo> typePtr;
    std::unordered_map<uint32_t, ArrInfo> typeArr;
    std::unordered_map<uint32_t, VecInfo> typeVec;
    std::unordered_set<uint32_t> typeScalar32;
    std::unordered_map<uint32_t, uint32_t> vec4TypeByScalar;
    std::unordered_map<uint32_t, uint32_t> ptrInTypeByPointee;
    std::unordered_map<uint32_t, VarInfo> vars;
    std::vector<uint32_t> varOrder;
    uint32_t typeU32 = 0;
    std::unordered_map<uint32_t, uint32_t> constU32; // value -> id

    for (const auto &ins : insns) {
        if (ins.op == 71u && ins.args.size() >= 2) {
            uint32_t tid = ins.args[0];
            uint32_t dec = ins.args[1];
            if (dec == 11u && ins.args.size() >= 3) {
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
            if (ins.args[2] == 0u && typeU32 == 0) typeU32 = ins.args[0];
        } else if (ins.op == 22u && ins.args.size() >= 2 && ins.args[1] == 32u) {
            typeScalar32.insert(ins.args[0]);
        } else if (ins.op == 23u && ins.args.size() >= 3) {
            typeVec[ins.args[0]] = VecInfo{ins.args[1], ins.args[2]};
            if (ins.args[2] == 4u && vec4TypeByScalar.find(ins.args[1]) == vec4TypeByScalar.end()) {
                vec4TypeByScalar[ins.args[1]] = ins.args[0];
            }
        } else if (ins.op == 32u && ins.args.size() >= 3) {
            typePtr[ins.args[0]] = PtrInfo{ins.args[1], ins.args[2]};
            if (ins.args[1] == 1u && ptrInTypeByPointee.find(ins.args[2]) == ptrInTypeByPointee.end()) {
                ptrInTypeByPointee[ins.args[2]] = ins.args[0];
            }
        } else if (ins.op == 28u && ins.args.size() >= 3) {
            typeArr[ins.args[0]] = ArrInfo{ins.args[1], ins.args[2]};
        } else if (ins.op == 59u && ins.args.size() >= 3) {
            vars[ins.args[1]] = VarInfo{ins.args[0], ins.args[2]};
            varOrder.push_back(ins.args[1]);
        } else if (ins.op == 43u && ins.args.size() >= 3 && typeU32 != 0 && ins.args[0] == typeU32) {
            if (constU32.find(ins.args[2]) == constU32.end()) {
                constU32[ins.args[2]] = ins.args[1];
            }
        } else if ((ins.op == 65u || ins.op == 66u) && ins.args.size() >= 3) {
            varHasAccessChain.insert(ins.args[2]);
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

    // Pass 4: Fragment shader Input Component merging
    struct FsCompVar {
        uint32_t varId = 0;
        uint32_t origType = 0;
        uint32_t scalarType = 0;
        uint32_t comp = 0;
        uint32_t count = 0;
        std::vector<uint32_t> interp;
    };
    struct FsMergedLoc {
        uint32_t loc = 0;
        uint32_t scalarType = 0;
        uint32_t vec4Type = 0;
        bool allocVec4 = false;
        uint32_t ptrInVec4 = 0;
        bool allocPtr = false;
        uint32_t mergedVarId = 0;
        std::vector<uint32_t> interp;
    };
    struct FsMergeTarget {
        uint32_t mergedVarId = 0;
        uint32_t vec4Type = 0;
        uint32_t origType = 0;
        uint32_t comp = 0;
        uint32_t count = 0;
    };

    std::vector<FsMergedLoc> fsMergedLocs;
    std::unordered_map<uint32_t, FsMergeTarget> fsMergeMap;
    if (isFragment && hasCompDec) {
        std::map<uint32_t, std::vector<FsCompVar>> byLoc;
        for (uint32_t vid : varOrder) {
            const auto &vi = vars[vid];
            if (vi.sc != 1u) continue; // Input only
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
            byLoc[lit->second].push_back(FsCompVar{vid, pt, scalarT, c, cnt, std::move(interp)});
        }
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
                    v.comp + v.count > 4u || varHasAccessChain.find(v.varId) != varHasAccessChain.end()) {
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

            FsMergedLoc ml{};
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
            auto p4it = ptrInTypeByPointee.find(ml.vec4Type);
            if (p4it != ptrInTypeByPointee.end()) {
                ml.ptrInVec4 = p4it->second;
            } else {
                ml.ptrInVec4 = allocId();
                ml.allocPtr = true;
                ptrInTypeByPointee[ml.vec4Type] = ml.ptrInVec4;
            }
            ml.mergedVarId = allocId();
            for (const auto &v : grp) {
                fsMergeMap[v.varId] = FsMergeTarget{ml.mergedVarId, ml.vec4Type, v.origType, v.comp, v.count};
            }
            fsMergedLocs.push_back(std::move(ml));
        }
    }

    const bool wrapIn = !inMembers.empty();
    const bool wrapOut = !outMembers.empty();
    const bool mergeFsInputs = !fsMergedLocs.empty();
    if (!hasDebugName && !stripGeomStreams && !wrapIn && !wrapOut && !mergeFsInputs) {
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

    const uint32_t maxMemberIdx = static_cast<uint32_t>(
        std::max(inMembers.size(), outMembers.size()));
    bool needTypeU32 = false;
    std::vector<std::pair<uint32_t, uint32_t>> newConstsU32; // (val, id)
    if (wrapIn || wrapOut) {
        if (typeU32 == 0) {
            typeU32 = allocId();
            needTypeU32 = true;
        }
        for (uint32_t k = 0; k < maxMemberIdx; ++k) {
            if (constU32.find(k) == constU32.end()) {
                uint32_t cid = allocId();
                constU32[k] = cid;
                newConstsU32.emplace_back(k, cid);
            }
        }
    }

    std::vector<detail::SpvInsn> outInsns;
    outInsns.reserve(insns.size() + 32);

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
        for (const auto &ml : fsMergedLocs) {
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
        for (const auto &ml : fsMergedLocs) {
            if (ml.allocVec4) {
                outInsns.push_back(detail::SpvInsn{23u, {ml.vec4Type, ml.scalarType, 4u}});
            }
            if (ml.allocPtr) {
                outInsns.push_back(detail::SpvInsn{32u, {ml.ptrInVec4, 1u, ml.vec4Type}});
            }
            outInsns.push_back(detail::SpvInsn{59u, {ml.ptrInVec4, ml.mergedVarId, 1u}});
        }
    };

    for (const auto &ins : insns) {
        const uint16_t op = ins.op;
        const auto &a = ins.args;

        if (op == 5u || op == 6u) continue;
        if (stripGeomStreams && op == 17u && a.size() == 1 && a[0] == 54u) continue;

        // Update OpEntryPoint interface list: replace wrapped GS vars and merged FS vars
        if (op == 15u && a.size() >= 3 && (wrapIn || wrapOut || mergeFsInputs)) {
            // Find end of NUL-terminated name starting at a[2]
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
            std::unordered_set<uint32_t> addedFsMerged;
            for (size_t k = ifaceStart; k < a.size(); ++k) {
                uint32_t id = a[k];
                if (inVarToIdx.find(id) != inVarToIdx.end()) {
                    if (!addedIn) { ep.args.push_back(inVarId); addedIn = true; }
                } else if (outVarToIdx.find(id) != outVarToIdx.end()) {
                    if (!addedOut) { ep.args.push_back(outVarId); addedOut = true; }
                } else {
                    auto fmit = fsMergeMap.find(id);
                    if (fmit != fsMergeMap.end()) {
                        if (addedFsMerged.insert(fmit->second.mergedVarId).second) {
                            ep.args.push_back(fmit->second.mergedVarId);
                        }
                    } else {
                        ep.args.push_back(id);
                    }
                }
            }
            outInsns.push_back(std::move(ep));
            continue;
        }

        // Drop old decorations on wrapped GS BuiltIn vars or merged FS Input vars
        if (op == 71u && a.size() >= 2) {
            if (a.size() >= 3 && a[1] == 11u &&
                (inVarToIdx.find(a[0]) != inVarToIdx.end() || outVarToIdx.find(a[0]) != outVarToIdx.end())) {
                continue;
            }
            if (fsMergeMap.find(a[0]) != fsMergeMap.end()) {
                continue;
            }
        }

        if (!emittedDecs && detail::IsTypeOrConstOrGlobalVarOp(op)) {
            emitBlockDecorations();
            emittedDecs = true;
        }

        // Drop old bare OpVariables
        if (op == 59u && a.size() >= 3 &&
            (inVarToIdx.find(a[1]) != inVarToIdx.end() ||
             outVarToIdx.find(a[1]) != outVarToIdx.end() ||
             fsMergeMap.find(a[1]) != fsMergeMap.end())) {
            continue;
        }

        // Emit new Block structs/vars/consts right before the first OpFunction (all elemTypes are already declared)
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
        }

        // Rewrite direct OpStore to wrapped Output var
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
        }

        // Rewrite direct OpLoad from wrapped Output var or merged FS Input var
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
            auto fmit = fsMergeMap.find(a[2]);
            if (fmit != fsMergeMap.end()) {
                const auto &mt = fmit->second;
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
    out.reserve(wordCount + 64);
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
