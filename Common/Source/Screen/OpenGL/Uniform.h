/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   Uniform.h
 * Author: Bruno de Lacheisserie
 */

#pragma once

#include <concepts>
#include <type_traits>

#define GLM_FORCE_CTOR_INIT
#include <glm/glm.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "Screen/OpenGL/Shaders.hpp"
#include "Screen/OpenGL/Program.hpp"

/**
 * @file Uniform.h
 * @brief Wrapper for OpenGL uniform variables with type safety.
 *
 * usage of these classes ensures that uniform variables are set correctly
 * according to their types, preventing common OpenGL mistakes.
 * 
 * example usage:
 *   Uniform<float> uTime(program, "uTime");
 *   uTime.Set(1.0f);
 *
 *   Uniform<glm::vec3> uColor(program, "uColor");
 *   uColor.Set(glm::vec3(1.0f, 0.0f, 0.0f));
 *
 *   Uniform<TextureUnit> uTexture(program, "uTexture");
 *   uTexture.Set(TextureUnit{0});
 */

// OpenGL texture unit wrapper : to avoid confusion with a plain int
struct TextureUnit {
  GLint index;
};

namespace detail {

inline void Upload(GLint l, float v) {
  glUniform1f(l, v);
}

inline void Upload(GLint l, bool v) {
  glUniform1i(l, v);
}

inline void Upload(GLint l, TextureUnit v) {
  glUniform1i(l, v.index);
}

inline void Upload(GLint l, const glm::vec2& v) {
  glUniform2f(l, v.x, v.y);
}

inline void Upload(GLint l, const glm::vec3& v) {
  glUniform3f(l, v.x, v.y, v.z);
}

inline void Upload(GLint l, const glm::mat4& m) {
  glUniformMatrix4fv(l, 1, GL_FALSE, glm::value_ptr(m));
}

}  // namespace detail

template <typename T>
class Uniform {
  const GLint location;

 public:
  /**
   * @brief Constructs a Uniform object for the given program and uniform name.
   * @param program The OpenGL program containing the uniform.
   * @param name The name of the uniform variable.
   */
  Uniform(GLProgram& program, const char* name)
      : location(program.GetUniformLocation(name)) {}

  /**
   * @brief Sets the value of the uniform variable.
   * @param value The value to set.
   */
  void Set(const T& value) const {
    detail::Upload(location, value);
  }

  /**
   * @brief Deleted overload to prevent implicit conversions (double -> float, int -> bool, etc.).
   */ 
  template <typename U>
    requires(!std::same_as<std::remove_cvref_t<U>, T>)
  void Set(U&&) const = delete;
};
