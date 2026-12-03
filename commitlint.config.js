// Used by .github/workflows/commit-lint.yml. Same types as .githooks/commit-msg and AGENTS.md;
// config-conventional also limits body and footer lines to 100 characters.
module.exports = {
  extends: ['@commitlint/config-conventional'],
  rules: {
    'type-enum': [2, 'always',
      ['feat', 'fix', 'docs', 'test', 'refactor', 'perf', 'build', 'ci', 'chore', 'revert']],
  },
};
