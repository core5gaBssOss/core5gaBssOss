{{/*
The NF's config: the generated files/easdf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "easdf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/easdf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
