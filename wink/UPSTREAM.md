# Upstream commits that are left out

This branch merges mesa-wink's `wink` branch. The commits below came in with a
merge and were reverted in it, so a later merge does not bring them back by
itself. Look at each one again when merging: take it if upstream has fixed what
is described here, by reverting the revert.

| commit | what it does | reverted by |
| --- | --- | --- |
| `3312012b5a6` | glthread: `glGen*` and `glCreate*` without waiting for the driver thread | `83bbbf42258` |
| `10e12a66ba1` | the same outside the core profile | `303dc2912c4` |
| `03a349d29a1` | flat varyings draw from an index buffer that is reordered once | `ed8d869f78c` |
| `1b4897c9e05` | texture copies and blits are recorded into the pending batch | `8449c3d2cb7` |

**`3312012b5a6` and `10e12a66ba1`.** The driver thread reserves names by
creating 32 objects at a time in the table that the application's calls read.

* A name that nobody was given is an object. `glIsTexture` says so, a core
  context binds it, and a compatibility context refuses it for another target.
* A deletion of such a name can be overtaken by the refill that hands it out.
* A context that is destroyed leaves its unused objects to the contexts it
  shares with.
* The smoke test `made_up_names` went with them. It came in with `16399676671`,
  whose other changes stay.

**`03a349d29a1`.** The reordered copy of a whole index buffer is kept until the
count of bytes written to the source moves.

* That count moves when a write is recorded, not when it reaches the device. A
  second driver thread that reorders the buffer in between keeps the old indices
  under the new count.
* The reordered buffer is written without a check that it could be allocated.

**`1b4897c9e05`.** A copy between two textures and a blit no longer submit the
batch, which saves two submits for each copy.

* A colour target whose view is of another format class is drawn through a
  scratch texture. That is filled when the target is bound and copied back at a
  submit. It relies on each copy and blit submitting what came before.
* With a copy still in the batch, the scratch is filled without it and writes
  the old texels back over it.
* So the scratch texels have to move at the edges of the pass that draws to
  them, on the encoder of the batch. A scratch that cannot be had, or whose
  copies are refused, must then not cost the other draws on that encoder. A
  first try at that is not in this repository. After a failed allocation it
  still lost a clear that works today, could spoil a later batch, and could hold
  memory for as long as another context had a batch open.
* A copy in the batch is also a write of its context, for views that another
  context makes of the same texture.
