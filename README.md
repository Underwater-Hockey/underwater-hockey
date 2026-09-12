# PoolSnorkeler

Unreal Engine project.

## Repository setup

This repository uses [Git LFS](https://git-lfs.com) for Unreal binary assets
(`.uasset`, `.umap`, textures, audio, meshes). Install it before cloning or
pushing, or binary assets will be committed directly into git history.

```bash
git lfs install
```

Generated directories (`Binaries/`, `Intermediate/`, `Saved/`,
`DerivedDataCache/`) are ignored. They are rebuilt by the editor and should
never be committed.

## Cloning

```bash
git clone https://github.com/Underwater-Hockey/PoolSnorkeler.git
cd PoolSnorkeler
```

Then open the `.uproject` file in Unreal Editor. For C++ projects, right-click
the `.uproject` and choose "Generate Visual Studio project files" first.

## Adding the project files for the first time

From the directory containing the `.uproject`:

```bash
git lfs install
git add .gitattributes .gitignore
git add .
git commit -m "Add PoolSnorkeler Unreal project"
git push -u origin <branch-name>
```

Confirm LFS picked up the assets before pushing:

```bash
git lfs ls-files | head
```
