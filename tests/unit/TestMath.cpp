#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

// Guards the RHI clip-space convention configured on xv_math (ADR-003/005):
// depth range 0..1, radians.
TEST_CASE( "GLM is configured for 0..1 depth", "[math]" )
{
  const glm::mat4 proj = glm::perspective( glm::radians( 60.0f ), 1.0f, 0.1f, 100.0f );

  const glm::vec4 nearPoint = proj * glm::vec4( 0.0f, 0.0f, -0.1f, 1.0f );
  const glm::vec4 farPoint = proj * glm::vec4( 0.0f, 0.0f, -100.0f, 1.0f );
  CHECK( nearPoint.z / nearPoint.w == Catch::Approx( 0.0f ).margin( 1e-5 ) );
  CHECK( farPoint.z / farPoint.w == Catch::Approx( 1.0f ).margin( 1e-5 ) );
}
