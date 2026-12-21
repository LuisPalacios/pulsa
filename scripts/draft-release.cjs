// The only write job. I validate everything before creating a draft and never edit a release.
const fs = require('node:fs')
const { createHash } = require('node:crypto')

module.exports = async function draftRelease(github, context, commit, directory = 'packages') {
  const { repo, ref, runId, eventName } = context
  if (eventName !== 'push' || !/^refs\/tags\/v\d+\.\d+\.\d+$/.test(ref) || !/^[0-9a-f]{40}$/.test(commit)) {
    throw new Error('Expected a version tag push and a full commit ID')
  }
  const tag = ref.slice('refs/tags/'.length)
  const { data: target } = await github.rest.repos.getCommit({ ...repo, ref: 'refs/tags/' + tag })
  if (target.sha !== commit) throw new Error('Tag moved since the build')

  const files = new Map()
  const names = ['pulsa-linux-x86_64.tar.gz', 'pulsa-macos-arm64.zip', 'pulsa-windows-x64.zip']
  let manifest = ''
  for (const name of names) {
    const folder = directory + '/package-' + name.split('-')[1]
    const entries = fs.readdirSync(folder, { withFileTypes: true })
    if (entries.length !== 1 || !entries[0].isFile() || entries[0].name !== name) {
      throw new Error('Expected exactly ' + name)
    }
    const data = fs.readFileSync(folder + '/' + name)
    if (!data.length) throw new Error('Empty package: ' + name)
    files.set(name, data)
    manifest += createHash('sha256').update(data).digest('hex') + '  ' + name + '\n'
  }
  files.set('checksums.sha256', Buffer.from(manifest))

  const existing = await github.paginate(github.rest.repos.listReleases, { ...repo, per_page: 100 })
  if (existing.some(release => release.tag_name === tag)) {
    throw new Error('A release or draft already exists for ' + tag + '. Inspect it before retrying.')
  }
  const run = 'https://github.com/' + repo.owner + '/' + repo.repo + '/actions/runs/' + runId
  const { data: draft } = await github.rest.repos.createRelease({
    ...repo, tag_name: tag, target_commitish: commit, draft: true, name: 'Pulsa ' + tag,
    body: 'Built from ' + commit + ' in [GitHub Actions](' + run + ').\n\n<!-- pulsa-run ' + runId + ' -->'
  })
  if (!draft.draft) throw new Error('Expected a draft release')
  for (const [name, data] of files) {
    await github.rest.repos.uploadReleaseAsset({ ...repo, release_id: draft.id, name, data })
  }
}
