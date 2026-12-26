# libSceAgcDriver

## add Functional

- [Barycentrics of rect lists](../../../core/libs/prx/libSceAgcDriver/Graphics/src/Pipeline.cpp) (libSceAgcDriver) - a pixel program that reads I and J in a rect list gets the weights of the three given vertices from the expanded vertex function, extrapolated to -1, 1 and 1 at the fourth corner, so both of Metal's triangles lie on one plane. Perspective and linear weights are the same there, because a rect list needs equal W at its corners. That the console extends the plane past the diagonal follows from its interpolating all other parameters that way and is not measured for I and J themselves. Centroid inputs take the pixel center, as in other primitives. A pixel program that runs once per sample and reads barycentrics throws in a rect list, because no test covers it.
