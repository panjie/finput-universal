return function(candidate)
  -- Keep the genuine candidate for learning, deletion and inline preedit.
  return ShadowCandidate(candidate, candidate.type, "", "finput_model_word/" .. candidate.comment)
end
