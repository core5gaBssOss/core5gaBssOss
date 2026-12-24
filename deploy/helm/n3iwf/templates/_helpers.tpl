{{/*
The NF's config: the generated files/n3iwf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "n3iwf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/n3iwf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
