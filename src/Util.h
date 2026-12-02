#pragma once
#include "PCH.h"

namespace util
{
	// The member that holds a geometry's shader property is named differently between CommonLibSSE
	// versions. These helpers use whichever one exists, so a rename can't break the build.
	template <class R>
	inline RE::NiObject* ShaderPropOfImpl(R& rd)
	{
		if constexpr (requires { rd.shaderProperty.get(); }) return rd.shaderProperty.get();
		else if constexpr (requires { rd.properties[1].get(); }) return rd.properties[1].get();
		else return nullptr;
	}

	template <class R>
	inline bool SetShaderPropImpl(R& rd, RE::NiProperty* p)
	{
		if constexpr (requires { rd.shaderProperty.reset(p); }) { rd.shaderProperty.reset(p); return true; }
		else if constexpr (requires { rd.properties[1].reset(p); }) { rd.properties[1].reset(p); return true; }
		else return false;
	}

	inline RE::NiObject* ShaderPropOf(RE::BSGeometry* g) { return g ? ShaderPropOfImpl(g->GetGeometryRuntimeData()) : nullptr; }
	inline bool SetShaderProp(RE::BSGeometry* g, RE::NiProperty* p) { return g && SetShaderPropImpl(g->GetGeometryRuntimeData(), p); }

	inline void ForEachGeometry(RE::NiAVObject* n, const std::function<void(RE::BSGeometry*)>& fn)
	{
		if (!n) return;
		if (auto* g = n->AsGeometry()) fn(g);
		if (auto* node = n->AsNode())
			for (auto& child : node->GetChildren()) ForEachGeometry(child.get(), fn);
	}
}
