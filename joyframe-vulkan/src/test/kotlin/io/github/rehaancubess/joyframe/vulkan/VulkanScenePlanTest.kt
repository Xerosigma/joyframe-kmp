// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.*
import io.github.rehaancubess.joyframe.render.math.Vec3
import org.junit.Assert.*
import org.junit.Test

class VulkanScenePlanTest {
    private val solid = GpuMaterial("solid", PackedColor(0xff336699.toInt()))
    private val alpha = GpuMaterial("alpha", PackedColor(0x80336699.toInt()), cullMode = GpuCullMode.Back)
    private fun mesh(id: String, offset: Float = 0f) = IndexedMesh(id,
        listOf(Vec3(offset, 0f, 0f), Vec3(offset + 1f, 0f, 0f), Vec3(offset, 1f, 0f)),
        List(3) { Vec3(0f, 0f, 1f) }, emptyList(), listOf(0, 1, 2),
        listOf(MeshPrimitive(0, 3, "solid")), Bounds3(Vec3(offset, 0f, 0f), Vec3(offset + 1f, 1f, 0f)))
    private val assets = GpuSceneAssets("fixture", linkedMapOf("a" to mesh("a"), "b" to mesh("b", 2f)),
        mapOf("solid" to solid, "alpha" to alpha), mapOf("model" to ModelDefinition("model",
            listOf(ModelPart("a", materialSlot = "paint")))))
    private val camera = GpuCamera(Vec3.ZERO, Vec3(0f, 0f, -1f),
        verticalFovDegrees = 90f, nearPlane = 0.1f, farPlane = 100f)

    @Test fun packedBankKeepsLocalIndicesAndOffsets() {
        val bank = packMeshes(assets)
        assertEquals(MeshSlice(0, 0), bank.slices["a"])
        assertEquals(MeshSlice(3, 3), bank.slices["b"])
        assertArrayEquals(intArrayOf(0, 1, 2, 0, 1, 2), bank.indices)
        assertEquals(2f, bank.vertices[3 * VERTEX_FLOATS], 0f)
        assertEquals(1f, bank.vertices[5], 0f)
        assertEquals(0f, bank.vertices[6], 0f)
    }

    @Test fun frameUniformLayoutUsesSeparateEyeAndSceneLighting() {
        val frame = GpuSceneFrame(assets, camera, SceneEnvironment(), listOf(
            DirectionalLight(Vec3(1f, -2f, 3f), PackedColor.White, 2f)), emptyList(), 0, 0f)
        val eye = camera.copy(eye = Vec3(3f, 4f, 5f))
        val vp = GpuDrawMatrices.vulkanViewProjection(eye, 1f)
        val uniforms = frameUniforms(frame, eye, vp)
        assertEquals(FRAME_FLOATS, uniforms.size)
        assertArrayEquals(vp, uniforms.copyOfRange(0, 16), 0f)
        assertArrayEquals(floatArrayOf(3f, 4f, 5f, 0f), uniforms.copyOfRange(16, 20), 0f)
        assertArrayEquals(floatArrayOf(1f, -2f, 3f, 0f), uniforms.copyOfRange(24, 28), 0f)
        assertEquals(2f, uniforms[28], 0f)
        assertEquals(frame.environment.fogStart, uniforms[44], 0f)
        assertEquals(frame.environment.fogEnd, uniforms[45], 0f)
    }

    @Test fun materialTextureAndLightingParametersSurvivePlanning() {
        val tex = TextureData("tex", 1, 1, byteArrayOf(-1, -1, -1, -1))
        val textured = solid.copy(albedo = tex.id, roughness = 0.3f, metallic = 0.7f,
            emissive = PackedColor.White, emissiveStrength = 0.2f)
        val uvMesh = mesh("a").let { IndexedMesh(it.id, it.positions, it.normals,
            listOf(Vec2f(0f,0f), Vec2f(1f,0f), Vec2f(0f,1f)), it.indices, it.primitives, it.bounds) }
        val data = assets.copy(meshes = mapOf("a" to uvMesh), materials = mapOf("solid" to textured),
            textures = mapOf(tex.id to tex))
        val transform = Transform3D(translation = Vec3(0f,0f,-2f))
        val instance = SceneInstance("test", InstanceKind.Dynamic, "model", transform, transform, 1f,
            mapOf("paint" to "solid"), hitFlash = 0.4f)
        val frame = GpuSceneFrame(data, camera, SceneEnvironment(), emptyList(), listOf(instance), 0, 0f)
        val draw = collectDraws(frame, camera).single()
        assertEquals("tex", draw.textureId)
        assertEquals(DRAW_FLOATS, draw.push.size)
        assertEquals(-2f, draw.push[14], 0f)
        assertEquals(0.2f + 0.4f * 0.9f, draw.push[20], 0.0001f)
        assertEquals(0f, draw.push[23], 0f)
        assertEquals(1f, draw.push[27], 0f)
        assertEquals(0.3f, draw.push[24], 0f)
        assertEquals(0.7f, draw.push[25], 0f)
        assertEquals(1f, packMeshes(data).vertices[VERTEX_FLOATS + 6], 0f)
    }

    @Test fun waterUniformsMatchSharedWavePackAndAsymmetricSky() {
        val f = io.github.rehaancubess.joyframe.render.PerspectiveFrustum(-0.8f, 1.2f, -0.5f, 1.1f, 0.1f, 100f)
        val frame = GpuSceneFrame(assets, camera, SceneEnvironment(), emptyList(), emptyList(), 0, 13f)
        val uniforms = frameUniforms(frame, camera, GpuDrawMatrices.vulkanViewProjection(camera, 1f, f),
            1f, f)
        val expected = FloatArray(20).also { frame.water.packSwell(it, frame.renderTimeSeconds) }
        assertArrayEquals(expected, uniforms.copyOfRange(84, 104), 0f)
        assertArrayEquals(floatArrayOf(-0.8f, 1.2f, -0.5f, 1.1f), uniforms.copyOfRange(80, 84), 0f)
        assertEquals(13f, uniforms[47], 0f)
        assertEquals(frame.water.inverseMaximumAmplitude, uniforms[107], 0f)
        assertEquals(frame.vortex.dishEnergy, uniforms[132], 0f)
        assertEquals(0f, uniforms[66], 0f)
    }

    @Test fun shadowDepthAndCasterSelection() {
        val light = DirectionalLight(Vec3(0f,-1f,0f))
        val matrix = GpuDrawMatrices.vulkanShadowViewProjection(light.direction, Vec3.ZERO, 1024)
        fun depth(y: Float): Float = matrix[6] * y + matrix[14]
        assertEquals(0.5f, depth(0f), 0.001f)
        assertTrue(depth(100f) < depth(0f))
        val transform = Transform3D()
        fun instance(id: String, kind: InstanceKind, material: String) = SceneInstance(id,
            kind, "model", transform, transform, 1f, mapOf("paint" to material))
        val frame = GpuSceneFrame(assets, camera, SceneEnvironment(), listOf(light), listOf(
            instance("solid", InstanceKind.Static, "solid"),
            instance("effect", InstanceKind.Effect, "solid"),
            instance("alpha", InstanceKind.Dynamic, "alpha")), 0, 0f)
        assertEquals(1, collectDraws(frame, camera).count { it.castsShadow })
        val data = frameUniforms(frame, camera, GpuDrawMatrices.vulkanViewProjection(camera, 1f),
            lightVp = matrix, shadowSize = 1024)
        assertArrayEquals(matrix, data.copyOfRange(48,64), 0f)
        assertEquals(1f / 1024f, data[64], 0f)
        assertEquals(0.72f, data[66], 0f)
    }

    @Test fun instanceBatchesPreserveOrderedDrawsAndShadowOffsets() {
        fun draw(id: String, tag: Float, blend: Int = 0, depth: Boolean = true, caster: Boolean = true,
                 texture: String? = null) = FlatDraw(id, 0, 3,
            FloatArray(DRAW_FLOATS).also { it[12] = tag }, blend, 0, depth, tag, texture, caster)
        val draws = listOf(draw("a",1f), draw("b",2f), draw("a",3f),
            draw("a",4f,depth=false,caster=false), draw("a",5f),
            draw("a",6f,blend=1,depth=false,caster=false), draw("a",7f,blend=1,depth=false,caster=false))
        val plan = instancePlan(draws)
        assertEquals(listOf(2,1,1,1,1,1), plan.color.map { it.instanceCount })
        assertEquals(listOf(0,2,3,4,5,6), plan.color.map { it.firstInstance })
        assertEquals(listOf(3,1), plan.shadow.map { it.instanceCount })
        assertEquals(listOf(7,10), plan.shadow.map { it.firstInstance })
        val tags = (0 until plan.instances.size / DRAW_FLOATS).map { plan.instances[it * DRAW_FLOATS + 12] }
        assertEquals(listOf(1f,3f,2f,4f,5f,6f,7f,1f,3f,5f,2f), tags)
        val encoded = encodeBatches(plan.color, mapOf("a" to MeshSlice(0,0), "b" to MeshSlice(3,3))) { 42L }
        assertArrayEquals(intArrayOf(0,3,0,0,2,0,1,3,3,3,2,1,0,1), encoded.commands.copyOfRange(0,14))
        assertArrayEquals(LongArray(6) { 42L }, encoded.textures)
        assertTrue(instancePlan(emptyList()).instances.isEmpty())
    }

    @Test fun multiviewUniformsHaveIndependentEyesAndSharedShadowProjection() {
        val left = camera.copy(eye = Vec3(-0.03f,0f,0f), target = Vec3(-0.03f,0f,-1f))
        val right = camera.copy(eye = Vec3(0.03f,0f,0f), target = Vec3(0.03f,0f,-1f))
        val f = io.github.rehaancubess.joyframe.render.PerspectiveFrustum(-1f,0.9f,-1f,1f,0.1f,100f)
        val g = f.copy(leftTan = -0.9f, rightTan = 1f)
        val frame = GpuSceneFrame(assets, camera, SceneEnvironment(), emptyList(), emptyList(), 0, 3f)
        val light = GpuDrawMatrices.vulkanShadowViewProjection(Vec3(0f,-1f,0f), Vec3.ZERO, 1024)
        val both = stereoUniforms(frame, left, right, f, g, 1f, light, 1024)
        assertEquals(2 * FRAME_FLOATS, both.size)
        assertEquals(-0.03f, both[16], 0f)
        assertEquals(0.03f, both[FRAME_FLOATS + 16], 0f)
        assertEquals(-1f, both[80], 0f)
        assertEquals(-0.9f, both[FRAME_FLOATS + 80], 0f)
        assertArrayEquals(light, both.copyOfRange(48,64), 0f)
        assertArrayEquals(light, both.copyOfRange(FRAME_FLOATS+48,FRAME_FLOATS+64), 0f)
        assertEquals(Vec3.ZERO, stereoSortCamera(left,right).eye)
    }

    @Test fun textureUploadsBoundBytesAndCountAndKeepKeys() {
        val textures = linkedMapOf("first" to TextureData("a", 2, 2, ByteArray(16)),
            "large" to TextureData("b", 4, 4, ByteArray(64)),
            "third" to TextureData("c", 1, 1, ByteArray(4)),
            "fourth" to TextureData("d", 1, 1, ByteArray(4)),
            "fifth" to TextureData("e", 1, 1, ByteArray(4)))
        assertEquals(listOf(listOf("first"),listOf("large"),listOf("third","fourth"),listOf("fifth")),
            textureUploadGroups(textures, 32, 2).map { group -> group.map { it.key } })
        assertEquals(listOf(2,2,1), textureUploadGroups(textures, 128, 2).map { it.size })
        assertTrue(textureUploadGroups(emptyMap()).isEmpty())
    }

    @Test fun frustumRejectsOutsideBoundsButKeepsIntersectionsAndTransforms() {
        val frustum = VulkanFrustum(GpuDrawMatrices.vulkanViewProjection(camera, 1f))
        val bounds = Bounds3(Vec3(-0.5f,-0.5f,-0.5f), Vec3(0.5f,0.5f,0.5f))
        fun at(x: Float, z: Float, scale: Vec3 = Vec3(1f,1f,1f)) =
            GpuDrawMatrices.model(Transform3D(translation = Vec3(x,0f,z), scale = scale), Transform3D())
        assertTrue(frustum.intersects(bounds, at(0f,-2f)))
        assertFalse(frustum.intersects(bounds, at(5f,-2f)))
        assertFalse(frustum.intersects(bounds, at(0f,2f)))
        assertFalse(frustum.intersects(bounds, at(0f,-110f)))
        assertTrue(frustum.intersects(bounds, at(2.2f,-2f)))
        assertTrue(frustum.intersects(bounds, at(5f,-2f,Vec3(-8f,1f,1f))))
        val nearPoint = Bounds3(Vec3.ZERO, Vec3.ZERO)
        assertFalse(frustum.intersects(nearPoint, at(0f,-0.05f)))
        assertTrue(frustum.intersects(nearPoint, at(0f,-0.1f)))
        val rotated = GpuDrawMatrices.model(
            Transform3D(translation = Vec3(4f,0f,-2f), rotation = Vec3(0f,1.5707963f,0f)),
            Transform3D(scale = Vec3(1f,1f,6f)))
        assertTrue(frustum.intersects(bounds, rotated))
    }

    @Test fun cullingKeepsEitherEyeAndOffscreenShadowCastersAndWater() {
        val left = camera.copy(eye = Vec3(-2f,0f,0f), target = Vec3(-2f,0f,-1f))
        val right = camera.copy(eye = Vec3(2f,0f,0f), target = Vec3(2f,0f,-1f))
        val lf = VulkanFrustum(GpuDrawMatrices.vulkanViewProjection(left, 1f))
        val rf = VulkanFrustum(GpuDrawMatrices.vulkanViewProjection(right, 1f))
        val data = assets.copy(materials = assets.materials + ("water" to solid.copy(id="water",waterShade=1f)))
        fun instance(id: String, x: Float, material: String): SceneInstance {
            val t = Transform3D(translation = Vec3(x,0f,-2f))
            return SceneInstance(id, InstanceKind.Dynamic, "model", t,t,1f,mapOf("paint" to material))
        }
        val frame = GpuSceneFrame(data,camera,SceneEnvironment(),emptyList(),listOf(
            instance("right",3f,"solid"), instance("caster",20f,"solid"),
            instance("alpha",20f,"alpha"), instance("water",20f,"water")),0,0f)
        val mono = collectDraws(frame,left,listOf(lf))
        assertEquals(1, mono.count { it.inView })
        val stereo = collectDraws(frame,camera,listOf(lf,rf))
        assertEquals(2, stereo.count { it.inView })
        assertEquals(2, stereo.count { it.castsShadow })
        val batches = instancePlan(stereo)
        assertEquals(2, batches.color.sumOf { it.instanceCount })
        assertEquals(2, batches.shadow.sumOf { it.instanceCount })
        assertEquals(4 * DRAW_FLOATS, batches.instances.size)
        val noShadows = instancePlan(collectDraws(frame,camera,listOf(lf,rf),includeShadows=false))
        assertTrue(noShadows.shadow.isEmpty())
        assertEquals(2 * DRAW_FLOATS,noShadows.instances.size)
    }

    @Test fun fadingOpaqueUsesAlphaWithoutDepthWrites() {
        assertEquals(MaterialVariant(0, 0, true), materialVariant(solid, 1f))
        assertEquals(MaterialVariant(1, 0, false), materialVariant(solid, 0.4f))
        assertEquals(MaterialVariant(1, 1, false), materialVariant(alpha, 1f))
    }

    @Test fun visibleOpaqueThenFarToNearTransparentWithOverride() {
        fun instance(id: String, z: Float, material: String, visible: Boolean = true): SceneInstance {
            val transform = Transform3D(translation = Vec3(0f, 0f, z))
            return SceneInstance(id, InstanceKind.Dynamic, "model", transform, transform, 1f,
                mapOf("paint" to material), visible = visible)
        }
        val frame = GpuSceneFrame(assets, camera, SceneEnvironment(), emptyList(),
            listOf(instance("near", -2f, "alpha"), instance("solid", -4f, "solid"),
                instance("far", -6f, "alpha"), instance("hidden", -8f, "solid", false)), 0, 0f)
        val draws = collectDraws(frame, camera)
        assertEquals(listOf(0, 1, 1), draws.map { it.blend })
        assertEquals(listOf(16f, 36f, 4f), draws.map { it.distance })
        assertEquals(128f / 255f, draws[1].push[19], 0.0001f)
    }
}
