{{/*
The NF's config: the generated files/vae.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "vae.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/vae.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
