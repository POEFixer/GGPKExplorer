#pragma once
#include <cmath>
#include <cstring>
#include <imgui.h>

namespace GGPKExp {

/// Orbit camera of the model view. A model's floor is at +Z (up is -Z) and characters face -Y.
class MeshCamera {
public:
    /// The front view (yaw pi, pitch 0) at a default distance
    void Reset();

    /// The front view of a box, which fills about two thirds of the height
    void FitToBounds(const float bboxMin[3], const float bboxMax[3]);

    /// Mouse input over the last ImGui item (the canvas): left drag turns, right or middle drag
    /// pans, the wheel zooms
    void ProcessInput();

    void GetEyePosition(float& x, float& y, float& z) const;

    /// Moves the point the camera looks at and turns around; angle and distance stay.
    void SetTarget(float x, float y, float z) {
        m_targetX = x;
        m_targetY = y;
        m_targetZ = z;
    }

    // Matrices are float[16], row-major with row vectors.

    static void MatIdentity(float* m);
    static void MatMul(float* out, const float* a, const float* b);
    static void MatPerspective(float* out, float fovY, float aspect, float zn, float zf);
    static void MatLookAt(float* out, float eyeX, float eyeY, float eyeZ,
                          float tgtX, float tgtY, float tgtZ,
                          float upX, float upY, float upZ);
    static void MatTranspose(float* out, const float* in);

    void BuildViewMatrix(float* out) const;

    void BuildProjectionMatrix(float* out, float aspect) const;

    /// view * projection
    void BuildVPMatrix(float* out, float aspect) const;

    /// Distance of the near plane in front of the eye
    float NearPlane() const;

    /// Projects the world-space line a-b through a matrix of BuildVPMatrix into normalized
    /// device coordinates (-1..1, y up). The part nearer than `nearPlane` or behind the eye
    /// is cut off; false when nothing is left. A point is a line with a == b.
    static bool ProjectSegment(const float vp[16], float nearPlane, const float a[3], const float b[3],
                               ImVec2& outA, ImVec2& outB);

private:
    float m_yaw = 0.3f, m_pitch = 0.3f;
    float m_distance = 200.0f;
    float m_targetX = 0, m_targetY = 0, m_targetZ = 60.0f;
    bool m_rotating = false, m_panning = false;
};

} // namespace GGPKExp
